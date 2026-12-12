#include <cassert>
#include <iostream>
#include <string>

#include "db/Database.h"
#include "modules/account/AccountModule.h"
#include "modules/cultivation/CultivationCalc.h"
#include "modules/pet/PetModule.h"
#include "modules/pet/PetRules.h"
#include "net/HttpServer.h"
#include "util/Clock.h"

static void TestCultivationFragmentedVsSingleBitExact() {
    cultivation::State base;
    base.uid = 1001;
    base.realm = 5;
    base.level = 17;
    base.exp = 12345;
    base.lastSettledTick = 50000;
    base.remainder = 137;
    base.buffBps = 25000;          // +250%
    base.buffExpireTick = 53777;   // expires mid-window

    // Single-shot settlement over 10,000 ticks crossing buffExpireTick
    auto single = cultivation::SettlePreview(base, 60000);

    // Fragmented settlement in uneven prime-like steps crossing buffExpireTick
    cultivation::State cur = base;
    uint64_t t = 50000;
    const uint64_t steps[] = {1, 7, 13, 29, 101, 331, 997, 2298, 1, 2, 500, 1720, 4000};
    int64_t sumDelta = 0;
    for (uint64_t step : steps) {
        t += step;
        auto r = cultivation::SettlePreview(cur, t);
        sumDelta += r.deltaExp;
        cur = r.next;
    }
    assert(t == 60000);
    assert(cur.exp == single.next.exp);
    assert(cur.remainder == single.next.remainder);
    assert(sumDelta == single.deltaExp);
    assert(cur.buffBps == 0 && single.next.buffBps == 0);
    std::cout << "[PASS] TestCultivationFragmentedVsSingleBitExact (delta=" << sumDelta
              << ", rem=" << cur.remainder << ")\n";
}

static void TestCultivationCapsAndBreakthrough() {
    // 1. 12h window cap (864,000 ticks)
    cultivation::State s;
    s.uid = 1;
    s.lastSettledTick = 100;
    auto capped = cultivation::SettlePreview(s, 100 + 1000000ULL);
    assert(capped.cappedWindow);
    assert(capped.effectiveDt == cultivation::kMaxWindowTicks);
    assert(capped.next.lastSettledTick == 100 + 1000000ULL);

    // 2. Hard exp cap 10^15 + explicit overflow_exp + __int128 no-overflow check
    cultivation::State hi;
    hi.uid = 2;
    hi.realm = 100;
    hi.level = 1000;
    hi.exp = cultivation::kMaxExp - 50;
    hi.lastSettledTick = 1000;
    hi.buffBps = 40000;
    hi.buffExpireTick = 1000 + cultivation::kMaxWindowTicks;
    auto ov = cultivation::SettlePreview(hi, 1000 + cultivation::kMaxWindowTicks);
    assert(ov.next.exp == cultivation::kMaxExp);
    assert(ov.deltaExp == 50);
    assert(ov.overflowExp > 0);

    // 3. Breakthrough insufficient -> ok=false; sufficient -> ok=true
    cultivation::State b;
    b.realm = 0;
    b.level = 9;
    b.exp = cultivation::BreakthroughCost(0, 9) - 1;
    auto brFail = cultivation::TryBreakthrough(b);
    assert(!brFail.ok && brFail.requiredExp == cultivation::BreakthroughCost(0, 9));

    b.exp = cultivation::BreakthroughCost(0, 9);
    auto brOk = cultivation::TryBreakthrough(b);
    assert(brOk.ok && brOk.next.level == 10 && brOk.next.realm == 1 && brOk.next.exp == 0);
    std::cout << "[PASS] TestCultivationCapsAndBreakthrough (12h cap, 10^15 overflow, breakthrough)\n";
}

static void TestPetRulesAndTigerCap() {
    assert(pet::ValidateName("小老虎"));
    assert(!pet::ValidateName(""));
    assert(!pet::ValidateName(std::string(33, 'a')));
    assert(!pet::ValidateName("bad\nname"));

    assert(pet::ValidateSpeciesId("tiger"));
    assert(pet::ValidateSpeciesId("snow_tiger_01"));
    assert(!pet::ValidateSpeciesId("Tiger"));
    assert(!pet::ValidateSpeciesId("tiger-1"));
    assert(!pet::ValidateSpeciesId(""));

    assert(pet::ValidateAttrsJson("{}"));
    assert(pet::ValidateAttrsJson(R"({"coat":"orange","stats":{"hp":100,"tags":["cute"]}})"));
    assert(!pet::ValidateAttrsJson(R"({"a":{"b":{"c":{"d":1}}}})"));       // depth 4 rejected
    assert(!pet::ValidateAttrsJson(R"({"owner_uid":1})"));                 // forbidden key root
    assert(!pet::ValidateAttrsJson(R"({"meta":{"uid":1}})"));              // forbidden key nested
    assert(!pet::ValidateAttrsJson(R"({"meta":{"account":"ken"}})"));      // forbidden key nested
    assert(!pet::ValidateAttrsJson("{\"x\":\"" + std::string(4100, 'a') + "\"}"));  // >4096B

    pet::PetRecord tiger;
    tiger.speciesId = "tiger";
    tiger.acquiredAt = 1000000;
    auto g0 = pet::ComputeGrowth(tiger, 1000000);
    assert(std::string(g0.stage) == "cub" && g0.scalePermille == 1000 && !g0.capped);
    auto g30 = pet::ComputeGrowth(tiger, 1000000 + 30 * 3600);
    assert(std::string(g30.stage) == "juvenile" && g30.scalePermille == 1500 && !g30.capped);
    auto g180 = pet::ComputeGrowth(tiger, 1000000 + 180 * 3600);
    assert(std::string(g180.stage) == "adult" && g180.scalePermille == 2200 && g180.capped);
    auto g9999 = pet::ComputeGrowth(tiger, 1000000 + 9999 * 3600);
    assert(std::string(g9999.stage) == "adult" && g9999.scalePermille == 2200 && g9999.capped);
    std::cout << "[PASS] TestPetRulesAndTigerCap (name/species/attrs depth&keys + adult tiger cap)\n";
}

static void TestUsersRouteCoexistence() {
    HttpServer http;
    Database db;
    ServerClock clk(60.0);
    RegisterPetModule(http, db, clk);
    {
        auto sweeper = RegisterAccountModule(http, db);
        assert(http.MatchRouteForTest("GET", "/api/users/100008/pets") != nullptr);
        assert(http.MatchRouteForTest("GET", "/api/users/100008/results") != nullptr);
        assert(http.MatchRouteForTest("GET", "/api/users/100008/other") == nullptr);
        assert(http.MatchRouteForTest("GET", "/api/pets/mine") != nullptr);
        assert(http.MatchRouteForTest("POST", "/api/internal/pets/grant") != nullptr);
    }
    std::cout << "[PASS] TestUsersRouteCoexistence (/api/users/<uid>/pets & /results coexist cleanly)\n";
}

int main() {
    TestCultivationFragmentedVsSingleBitExact();
    TestCultivationCapsAndBreakthrough();
    TestPetRulesAndTigerCap();
    TestUsersRouteCoexistence();
    std::cout << "ALL 4 BATCH-2 UNIT TEST GROUPS PASSED!\n";
    return 0;
}
