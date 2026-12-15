// modules/pet/PetRules.h — 宠物校验规则与 24 倍成长阶段纯整数计算（零 DB 依赖）
//
// 口径见 文档/游戏开发文档/四件并发开发.md：
//   - 每账号活跃上限 64 只；同时出战上限 3 只（status: 0 正常 / 1 休眠 / 2 出战）
//   - name 1~32 B UTF-8；species_id 1~32 B [a-z0-9_] 白名单
//   - attrs <= 4,096 B 合法 JSON 对象，嵌套 <= 3 层，禁 owner_uid / uid / account 键
//   - 24 倍成长（游戏日 = 现实 1 小时），小老虎长成大老虎封顶（adult，不越级）
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace pet {

constexpr int kMaxActivePets = 64;
constexpr int kMaxDeployedPets = 3;
constexpr size_t kMaxNameBytes = 32;
constexpr size_t kMaxSpeciesBytes = 32;
constexpr size_t kMaxAttrsBytes = 4096;
constexpr int kMaxAttrsDepth = 3;

struct PetRecord {
    long long id = 0;
    long long ownerUid = 0;
    std::string name;
    std::string speciesId;
    int level = 1;
    long long exp = 0;
    int status = 0;  // 0 正常 / 1 休眠 / 2 出战
    std::string attrsJson = "{}";
    long long acquiredAt = 0;
    long long createdAt = 0;
    long long updatedAt = 0;
};

struct GrowthInfo {
    const char* stage = "cub";  // cub / juvenile / adult
    int scalePermille = 1000;   // 1000 = 1.0x，成年大老虎封顶 2200（2.2x）
    long long gameDays = 0;
    bool capped = false;
};

inline bool ValidateName(std::string_view name) {
    if (name.empty() || name.size() > kMaxNameBytes) return false;
    for (unsigned char c : name) {
        if (c < 0x20 || c == 0x7F) return false;
    }
    return true;
}

inline bool ValidateSpeciesId(std::string_view s) {
    if (s.empty() || s.size() > kMaxSpeciesBytes) return false;
    for (char c : s) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) return false;
    }
    return true;
}

// 校验 attrs JSON：必须为 {...} 对象，字节 <= 4096，最大嵌套 <= 3 层，且任意层级禁 owner_uid/uid/account 键。
inline bool ValidateAttrsJson(std::string_view s) {
    if (s.empty() || s.size() > kMaxAttrsBytes) return false;
    size_t i = 0;
    auto skipWs = [&] {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
    };
    skipWs();
    if (i >= s.size() || s[i] != '{') return false;

    int depth = 0;
    char stack[kMaxAttrsDepth + 1]{};
    bool expectKey[kMaxAttrsDepth + 1]{};

    while (i < s.size()) {
        skipWs();
        if (i >= s.size()) break;
        char c = s[i];
        if (c == '{' || c == '[') {
            if (depth >= kMaxAttrsDepth) return false;
            stack[depth] = c;
            expectKey[depth] = (c == '{');
            ++depth;
            ++i;
        } else if (c == '}' || c == ']') {
            if (depth <= 0) return false;
            char open = stack[depth - 1];
            if ((c == '}' && open != '{') || (c == ']' && open != '[')) return false;
            --depth;
            ++i;
            if (depth == 0) {
                skipWs();
                return i == s.size();
            }
        } else if (c == '"') {
            size_t ks = ++i;
            while (i < s.size() && s[i] != '"') {
                if (s[i] == '\\') {
                    ++i;
                    if (i >= s.size()) return false;
                }
                ++i;
            }
            if (i >= s.size()) return false;
            std::string_view token = s.substr(ks, i - ks);
            ++i;
            if (depth > 0 && stack[depth - 1] == '{' && expectKey[depth - 1]) {
                if (token == "owner_uid" || token == "uid" || token == "account") return false;
                expectKey[depth - 1] = false;
            }
        } else if (c == ',') {
            if (depth <= 0) return false;
            if (stack[depth - 1] == '{') expectKey[depth - 1] = true;
            ++i;
        } else {
            ++i;
        }
    }
    return false;
}

// 24 倍成长（现实 1 小时 = 1 养成天）：小老虎幼年(0..29天) → 少年(30..179天) → 成年大老虎(>=180天封顶)
inline GrowthInfo ComputeGrowth(const PetRecord& p, long long nowEpoch) {
    GrowthInfo g;
    long long elapsedSec = (p.acquiredAt > 0 && nowEpoch > p.acquiredAt) ? (nowEpoch - p.acquiredAt) : 0;
    g.gameDays = elapsedSec / 3600LL;  // elapsedSec * 24 / 86400 == elapsedSec / 3600
    if (g.gameDays >= 180) {
        g.stage = "adult";
        g.scalePermille = 2200;
        g.capped = true;
    } else if (g.gameDays >= 30) {
        g.stage = "juvenile";
        g.scalePermille = 1500 + static_cast<int>((g.gameDays - 30) * 700 / 150);
        g.capped = false;
    } else {
        g.stage = "cub";
        g.scalePermille = 1000 + static_cast<int>(g.gameDays * 500 / 30);
        g.capped = false;
    }
    return g;
}

enum class GrantSaveStatus { Inserted, Existing, CapReached, DbError };

enum class GrantOutcome { Created, IdempotentReplay, CapReached, SaveError, AuditError };

struct GrantResult {
    GrantOutcome outcome = GrantOutcome::SaveError;
    PetRecord pet;
    bool compensated = false;
};

// 内部发放状态机（零 DB 依赖，生产与单测共用）：
// 1. Save 侧按 (owner_uid, grant_op_id) 幂等查询或原子落宠；命中已有记录直接返回同 pet_id 不双发、不重写审计。
// 2. 仅新落宠时写 Audit；若写 Audit 失败，立即在 Save 补偿逻辑删并清空 grant_op_id（不留无账活跃宠，允许同 op_id 安全重试）。
template <typename SaveFn, typename AuditFn, typename CompensateFn>
inline GrantResult ExecutePetGrant(SaveFn&& saveOrFind, AuditFn&& writeAudit, CompensateFn&& compensate) {
    GrantResult res;
    GrantSaveStatus st = saveOrFind(res.pet);
    if (st == GrantSaveStatus::Existing) {
        res.outcome = GrantOutcome::IdempotentReplay;
        return res;
    }
    if (st == GrantSaveStatus::CapReached) {
        res.outcome = GrantOutcome::CapReached;
        return res;
    }
    if (st != GrantSaveStatus::Inserted) {
        res.outcome = GrantOutcome::SaveError;
        return res;
    }
    if (!writeAudit(res.pet)) {
        res.compensated = compensate(res.pet.id);
        res.outcome = GrantOutcome::AuditError;
        return res;
    }
    res.outcome = GrantOutcome::Created;
    return res;
}

}  // namespace pet
