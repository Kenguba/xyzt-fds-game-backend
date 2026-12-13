// core/CubeTree.h — 正方体层级包模型（紧致扁平 Cube-BVH）与 parts_blob/cube_tree_blob 紧凑编解码
//
// 口径（Batch 3A 定版）：
//   - 内部节点采用紧致扁平正方体树 Linearized Cube-BVH（uint16_t node_id + half_side_mm），不强制严格八叉等分；
//   - 一期仅支持 ShapeType::Box(1) 与 ShapeType::Sphere(2)；ShapeType 3..5 一律拒绝（unsupported_shape_v1）；
//   - 二进制编码复用 Crc32c.h，支持小端定长校验。
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numeric>
#include <string>
#include <vector>

#include "core/Crc32c.h"

namespace xyzt {
namespace core {

enum class ShapeType : uint8_t {
    None = 0,
    Box = 1,
    Sphere = 2,
    Capsule = 3,
    Convex = 4,
    Mesh = 5,
};

enum NodeFlags : uint16_t {
    kSolid = 1u << 0,
    kTrigger = 1u << 1,
    kVisualOnly = 1u << 2,
    kClimbable = 1u << 3,
};

constexpr size_t kMaxBuildingParts = 256;
constexpr uint16_t kInvalidNodeId = 0xFFFFu;

struct PartSpec {
    int32_t cx_mm = 0, cy_mm = 0, cz_mm = 0;  // 相对建筑基点中心（mm）
    uint32_t hx_mm = 0, hy_mm = 0, hz_mm = 0; // Box 半长（mm）；Sphere 用 hx_mm 作为半径
    int32_t yaw_mdeg = 0;                     // 构件局部绕 Y 轴旋转 [0, 360000)
    uint8_t shape_type = static_cast<uint8_t>(ShapeType::Box);
    uint8_t layer = 0;                        // 碰撞层 0..31
    uint16_t flags = kSolid;                  // NodeFlags
    uint32_t mask = 0xFFFFFFFFu;              // 可碰撞层位掩码
};

// 紧凑正方体节点（32 B 对齐，零指针，直接支持线性数组序列化入 cube_tree_blob）
struct CubeNode {
    int32_t local_cx_mm = 0, local_cy_mm = 0, local_cz_mm = 0;
    uint32_t half_side_mm = 0;
    uint16_t first_child = kInvalidNodeId; // 0xFFFF 表示叶子
    uint16_t child_count = 0;              // 0 = 叶子，1..2 = 紧致子正方体数
    uint8_t shape_type = 0;
    uint8_t layer = 0;
    uint16_t flags = 0;
    uint32_t mask = 0;
    uint32_t shape_idx = 0;                // 叶子对应 shapes[] 下标
};
static_assert(sizeof(CubeNode) == 32, "CubeNode must be 32 bytes");

struct LeafShape {
    uint32_t hx_mm = 0, hy_mm = 0, hz_mm = 0; // Box: (hx,hy,hz); Sphere: hx_mm = radius_mm
    int32_t yaw_mdeg = 0;                     // [0, 360000)
};
static_assert(sizeof(LeafShape) == 16, "LeafShape must be 16 bytes");

struct CubeTree {
    std::vector<CubeNode> nodes;
    std::vector<LeafShape> shapes;
};

inline bool IsSupportedShapeV1(uint8_t st) noexcept {
    return st == static_cast<uint8_t>(ShapeType::Box) ||
           st == static_cast<uint8_t>(ShapeType::Sphere);
}

inline bool ValidatePartSpecV1(const PartSpec& p, std::string& err) {
    if (p.shape_type >= static_cast<uint8_t>(ShapeType::Capsule) &&
        p.shape_type <= static_cast<uint8_t>(ShapeType::Mesh)) {
        err = "unsupported_shape_v1";
        return false;
    }
    if (!IsSupportedShapeV1(p.shape_type)) {
        err = "invalid_shape_type";
        return false;
    }
    if (p.yaw_mdeg < 0 || p.yaw_mdeg >= 360000) {
        err = "invalid_part_yaw";
        return false;
    }
    if (p.layer >= 32) {
        err = "invalid_layer";
        return false;
    }
    if (p.shape_type == static_cast<uint8_t>(ShapeType::Box)) {
        if (p.hx_mm == 0 || p.hy_mm == 0 || p.hz_mm == 0) {
            err = "invalid_box_extents";
            return false;
        }
    } else if (p.hx_mm == 0) {
        err = "invalid_sphere_radius";
        return false;
    }
    return true;
}

// 计算单个构件在建筑局部坐标系下的保守紧致包围盒半长（旋转 Box 按 ceil(sqrt(2)) 近似 1415/1000 保守包覆）
inline void PartLocalBounds(const PartSpec& p,
                            int64_t& minx, int64_t& miny, int64_t& minz,
                            int64_t& maxx, int64_t& maxy, int64_t& maxz) noexcept {
    int64_t ex = p.hx_mm, ey = p.hy_mm, ez = p.hz_mm;
    if (p.shape_type == static_cast<uint8_t>(ShapeType::Sphere)) {
        ey = ez = ex;
    } else if (p.yaw_mdeg != 0) {
        int64_t r = ((ex + ez) * 1001LL + 999LL) / 1000LL;  // |cos|+|sin| <= sqrt(2) <= 1.415, ex+ez >= sqrt(2)*max
        ex = ez = r;
    }
    minx = static_cast<int64_t>(p.cx_mm) - ex;
    maxx = static_cast<int64_t>(p.cx_mm) + ex;
    miny = static_cast<int64_t>(p.cy_mm) - ey;
    maxy = static_cast<int64_t>(p.cy_mm) + ey;
    minz = static_cast<int64_t>(p.cz_mm) - ez;
    maxz = static_cast<int64_t>(p.cz_mm) + ez;
}

namespace detail {

inline uint16_t BuildCubeBvhRec(const std::vector<PartSpec>& parts,
                                std::vector<uint16_t>& order,
                                size_t begin, size_t end,
                                CubeTree& tree) {
    const uint16_t myId = static_cast<uint16_t>(tree.nodes.size());
    tree.nodes.emplace_back();

    int64_t bx0 = std::numeric_limits<int64_t>::max(), by0 = bx0, bz0 = bx0;
    int64_t bx1 = std::numeric_limits<int64_t>::min(), by1 = bx1, bz1 = bx1;
    uint16_t aggFlags = 0;
    uint32_t aggMask = 0;
    for (size_t i = begin; i < end; ++i) {
        int64_t x0, y0, z0, x1, y1, z1;
        PartLocalBounds(parts[order[i]], x0, y0, z0, x1, y1, z1);
        bx0 = std::min(bx0, x0); by0 = std::min(by0, y0); bz0 = std::min(bz0, z0);
        bx1 = std::max(bx1, x1); by1 = std::max(by1, y1); bz1 = std::max(bz1, z1);
        aggFlags |= parts[order[i]].flags;
        aggMask |= parts[order[i]].mask;
    }
    const int64_t cx = (bx0 + bx1) / 2;
    const int64_t cy = (by0 + by1) / 2;
    const int64_t cz = (bz0 + bz1) / 2;
    const int64_t hx = std::max(bx1 - cx, cx - bx0);
    const int64_t hy = std::max(by1 - cy, cy - by0);
    const int64_t hz = std::max(bz1 - cz, cz - bz0);
    const int64_t halfSide = std::max({hx, hy, hz, int64_t{1}});

    if (end - begin == 1) {
        const PartSpec& p = parts[order[begin]];
        const uint32_t sidx = static_cast<uint32_t>(tree.shapes.size());
        LeafShape ls;
        ls.hx_mm = p.hx_mm;
        ls.hy_mm = (p.shape_type == static_cast<uint8_t>(ShapeType::Sphere)) ? p.hx_mm : p.hy_mm;
        ls.hz_mm = (p.shape_type == static_cast<uint8_t>(ShapeType::Sphere)) ? p.hx_mm : p.hz_mm;
        ls.yaw_mdeg = p.yaw_mdeg;
        tree.shapes.push_back(ls);

        CubeNode& n = tree.nodes[myId];
        n.local_cx_mm = static_cast<int32_t>(cx);
        n.local_cy_mm = static_cast<int32_t>(cy);
        n.local_cz_mm = static_cast<int32_t>(cz);
        n.half_side_mm = static_cast<uint32_t>(halfSide);
        n.first_child = kInvalidNodeId;
        n.child_count = 0;
        n.shape_type = p.shape_type;
        n.layer = p.layer;
        n.flags = p.flags;
        n.mask = p.mask;
        n.shape_idx = sidx;
        return myId;
    }

    // 沿最长轴按构件中心中位切分，避免强制八叉等分切碎长廊/L 形墙
    int axis = 0;
    int64_t sx = bx1 - bx0, sy = by1 - by0, sz = bz1 - bz0;
    if (sy >= sx && sy >= sz) axis = 1;
    else if (sz >= sx && sz >= sy) axis = 2;

    const size_t mid = begin + (end - begin) / 2;
    std::nth_element(order.begin() + static_cast<ptrdiff_t>(begin),
                     order.begin() + static_cast<ptrdiff_t>(mid),
                     order.begin() + static_cast<ptrdiff_t>(end),
                     [&](uint16_t a, uint16_t b) {
                         const auto& pa = parts[a];
                         const auto& pb = parts[b];
                         int32_t ca = (axis == 0) ? pa.cx_mm : (axis == 1 ? pa.cy_mm : pa.cz_mm);
                         int32_t cb = (axis == 0) ? pb.cx_mm : (axis == 1 ? pb.cy_mm : pb.cz_mm);
                         return ca < cb;
                     });

    // 为满足扁平数组连续子下标（first_child .. first_child+child_count-1），先预留 2 个子槽
    const uint16_t firstChild = static_cast<uint16_t>(tree.nodes.size());
    tree.nodes.emplace_back();
    tree.nodes.emplace_back();

    // 递归构建左右子树并写入预留槽
    auto buildInto = [&](uint16_t slot, size_t b, size_t e) {
        CubeTree sub;
        std::vector<uint16_t> subOrder(order.begin() + static_cast<ptrdiff_t>(b),
                                       order.begin() + static_cast<ptrdiff_t>(e));
        BuildCubeBvhRec(parts, subOrder, 0, subOrder.size(), sub);
        const uint16_t nodeBase = static_cast<uint16_t>(tree.nodes.size());
        const uint32_t shapeBase = static_cast<uint32_t>(tree.shapes.size());
        tree.shapes.insert(tree.shapes.end(), sub.shapes.begin(), sub.shapes.end());
        CubeNode root = sub.nodes[0];
        if (root.child_count > 0) root.first_child = static_cast<uint16_t>(root.first_child - 1 + nodeBase);
        else root.shape_idx += shapeBase;
        tree.nodes[slot] = root;
        for (size_t i = 1; i < sub.nodes.size(); ++i) {
            CubeNode cn = sub.nodes[i];
            if (cn.child_count > 0) cn.first_child = static_cast<uint16_t>(cn.first_child - 1 + nodeBase);
            else cn.shape_idx += shapeBase;
            tree.nodes.push_back(cn);
        }
    };
    buildInto(firstChild, begin, mid);
    buildInto(static_cast<uint16_t>(firstChild + 1), mid, end);

    CubeNode& n = tree.nodes[myId];
    n.local_cx_mm = static_cast<int32_t>(cx);
    n.local_cy_mm = static_cast<int32_t>(cy);
    n.local_cz_mm = static_cast<int32_t>(cz);
    n.half_side_mm = static_cast<uint32_t>(halfSide);
    n.first_child = firstChild;
    n.child_count = 2;
    n.shape_type = static_cast<uint8_t>(ShapeType::None);
    n.layer = 0;
    n.flags = aggFlags;
    n.mask = aggMask;
    n.shape_idx = 0;
    return myId;
}

inline void PutU32(std::vector<uint8_t>& out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
}
inline uint32_t GetU32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

}  // namespace detail

inline bool BuildCubeTree(const std::vector<PartSpec>& parts, CubeTree& out, std::string& err) {
    out.nodes.clear();
    out.shapes.clear();
    if (parts.empty()) {
        err = "empty_parts";
        return false;
    }
    if (parts.size() > kMaxBuildingParts) {
        err = "too_many_parts";
        return false;
    }
    for (const auto& p : parts) {
        if (!ValidatePartSpecV1(p, err)) return false;
    }
    std::vector<uint16_t> order(parts.size());
    std::iota(order.begin(), order.end(), uint16_t{0});
    detail::BuildCubeBvhRec(parts, order, 0, order.size(), out);
    return true;
}

// 编码 cube_tree_blob: [16B head: 'CTB1', ver=1, node_count, shape_count, crc32c] + nodes + shapes
inline std::vector<uint8_t> EncodeCubeTreeBlob(const CubeTree& t) {
    std::vector<uint8_t> buf;
    buf.reserve(16 + t.nodes.size() * sizeof(CubeNode) + t.shapes.size() * sizeof(LeafShape));
    buf.insert(buf.end(), {'C', 'T', 'B', '1'});
    detail::PutU32(buf, 1u);
    detail::PutU32(buf, static_cast<uint32_t>(t.nodes.size()));
    detail::PutU32(buf, static_cast<uint32_t>(t.shapes.size()));
    detail::PutU32(buf, 0u);  // crc placeholder at offset 16 (total header 20B)
    const size_t bodyOff = buf.size();
    if (!t.nodes.empty()) {
        const auto* p = reinterpret_cast<const uint8_t*>(t.nodes.data());
        buf.insert(buf.end(), p, p + t.nodes.size() * sizeof(CubeNode));
    }
    if (!t.shapes.empty()) {
        const auto* p = reinterpret_cast<const uint8_t*>(t.shapes.data());
        buf.insert(buf.end(), p, p + t.shapes.size() * sizeof(LeafShape));
    }
    uint32_t crc = Crc32c(buf.data() + bodyOff, buf.size() - bodyOff);
    for (int i = 0; i < 4; ++i) buf[16 + i] = static_cast<uint8_t>((crc >> (i * 8)) & 0xFFu);
    return buf;
}

inline bool DecodeCubeTreeBlob(const uint8_t* data, size_t len, CubeTree& out) {
    out.nodes.clear();
    out.shapes.clear();
    if (!data || len < 20 || std::memcmp(data, "CTB1", 4) != 0) return false;
    if (detail::GetU32(data + 4) != 1u) return false;
    const uint32_t nc = detail::GetU32(data + 8);
    const uint32_t sc = detail::GetU32(data + 12);
    const uint32_t expectCrc = detail::GetU32(data + 16);
    if (nc == 0 || nc > 1024 || sc > kMaxBuildingParts) return false;
    const size_t need = 20 + static_cast<size_t>(nc) * sizeof(CubeNode) +
                        static_cast<size_t>(sc) * sizeof(LeafShape);
    if (len != need) return false;
    if (Crc32c(data + 20, len - 20) != expectCrc) return false;
    out.nodes.resize(nc);
    out.shapes.resize(sc);
    std::memcpy(out.nodes.data(), data + 20, nc * sizeof(CubeNode));
    if (sc > 0) std::memcpy(out.shapes.data(), data + 20 + nc * sizeof(CubeNode), sc * sizeof(LeafShape));
    return true;
}

// 编码 buildings.parts_blob: [16B head: 'BPB1', ver=1, part_count, crc32c] + PartSpec[]
inline std::vector<uint8_t> EncodePartsBlob(const std::vector<PartSpec>& parts) {
    std::vector<uint8_t> buf;
    buf.reserve(16 + parts.size() * sizeof(PartSpec));
    buf.insert(buf.end(), {'B', 'P', 'B', '1'});
    detail::PutU32(buf, 1u);
    detail::PutU32(buf, static_cast<uint32_t>(parts.size()));
    detail::PutU32(buf, 0u);  // crc placeholder
    if (!parts.empty()) {
        const auto* p = reinterpret_cast<const uint8_t*>(parts.data());
        buf.insert(buf.end(), p, p + parts.size() * sizeof(PartSpec));
    }
    uint32_t crc = Crc32c(buf.data() + 16, buf.size() - 16);
    for (int i = 0; i < 4; ++i) buf[12 + i] = static_cast<uint8_t>((crc >> (i * 8)) & 0xFFu);
    return buf;
}

inline bool DecodePartsBlob(const uint8_t* data, size_t len, std::vector<PartSpec>& out) {
    out.clear();
    if (!data || len < 16 || std::memcmp(data, "BPB1", 4) != 0) return false;
    if (detail::GetU32(data + 4) != 1u) return false;
    const uint32_t pc = detail::GetU32(data + 8);
    const uint32_t expectCrc = detail::GetU32(data + 12);
    if (pc == 0 || pc > kMaxBuildingParts) return false;
    if (len != 16 + static_cast<size_t>(pc) * sizeof(PartSpec)) return false;
    if (Crc32c(data + 16, len - 16) != expectCrc) return false;
    out.resize(pc);
    std::memcpy(out.data(), data + 16, pc * sizeof(PartSpec));
    return true;
}

}  // namespace core
}  // namespace xyzt
