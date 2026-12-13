// core/CollisionV1.h — 一期确定性纯整数碰撞引擎（Q30 CORDIC + __int128 + OBB SAT 15 轴 + Swept-AABB 薄墙兜底）
//
// 口径（Batch 3A 定版）：
//   - 全程纯整数（零浮点），跨平台确定性；
//   - 宽相合并 1/2 级：Chunk 邻格 + 世界 AABB（+4mm 外扩），直接下钻 Cube-BVH；
//   - 窄相一期支持 Box-Box（OBB SAT 15 轴）、Sphere-Box、Sphere-Sphere；
//   - 一期即内置高速移动 Swept-AABB + 整数 Slab TOI 兜底，堵死 200mm 薄墙 20m/s 隧穿；
//   - 宽相配对强制静静跳过，并按 (min(idA,idB), max(idA,idB)) 升序稳定排序。
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <utility>
#include <vector>

#include "core/CubeTree.h"

namespace xyzt {
namespace core {

constexpr int64_t kQ30 = 1LL << 30;
constexpr int64_t kAabbSafetyPadMm = 4;
constexpr uint32_t kCollisionFormulaVersion = 1;

struct Vec3Mm {
    int64_t x = 0, y = 0, z = 0;
};

struct AabbMm {
    int64_t min_x = 0, min_y = 0, min_z = 0;
    int64_t max_x = 0, max_y = 0, max_z = 0;

    bool Overlaps(const AabbMm& o) const noexcept {
        return !(max_x < o.min_x || min_x > o.max_x ||
                 max_y < o.min_y || min_y > o.max_y ||
                 max_z < o.min_z || min_z > o.max_z);
    }
};

struct TransformMm {
    int64_t anchor_x_mm = 0, anchor_y_mm = 0, anchor_z_mm = 0;
    int32_t yaw_mdeg = 0;         // [0, 360000)
    int32_t scale_permille = 1000; // 100..10000 (1000 = 1.0x)
};

struct ObbMm {
    Vec3Mm center;
    int64_t hx = 0, hy = 0, hz = 0;
    // 三个单位正交局部轴（Q30 定点，每轴模长 = kQ30）
    Vec3Mm axis[3] = {{kQ30, 0, 0}, {0, kQ30, 0}, {0, 0, kQ30}};
};

struct ContactResult {
    bool hit = false;
    uint64_t tick = 0;
    uint32_t formula_version = kCollisionFormulaVersion;
    uint64_t entity_a = 0;
    uint64_t entity_b = 0;
    uint16_t node_id_a = kInvalidNodeId;
    uint16_t node_id_b = kInvalidNodeId;
    int64_t toi_q30 = kQ30;  // 0..kQ30（0=起点即碰，kQ30=无连续命中或终点）
};

struct BroadPhaseBody {
    uint64_t entity_id = 0;
    bool is_static = true;
    uint8_t layer = 0;
    uint32_t mask = 0xFFFFFFFFu;
    AabbMm aabb;
};

// 纯整数 Q30 CORDIC 旋转（输入 mdeg in [0, 360000)，输出 cos/sin in [-kQ30, kQ30]）
inline void SinCosQ30(int32_t mdeg, int64_t& out_cos, int64_t& out_sin) noexcept {
    // 角度归一化到 [0, 360000)
    mdeg %= 360000;
    if (mdeg < 0) mdeg += 360000;

    // 象限折叠到 [0, 90000]
    int quad = mdeg / 90000;
    int32_t rem = mdeg % 90000;
    if (rem == 0) {
        static constexpr int64_t kC[4] = {kQ30, 0, -kQ30, 0};
        static constexpr int64_t kS[4] = {0, kQ30, 0, -kQ30};
        out_cos = kC[quad & 3];
        out_sin = kS[quad & 3];
        return;
    }

    // 角度表：atan(2^-i) 以 (1/360000) 圆周的 2^20 缩放单位表示：
    // angle_scaled = round(atan(2^-i) * (180000 / pi) * 2^12)
    // 1 mdeg = 4096 units (Q12 mdeg)，90000 mdeg = 368,640,000
    static constexpr int64_t kAtanQ12Mdeg[28] = {
        184320000LL, 108810545LL, 57492434LL, 29183978LL, 14649987LL, 7332297LL,
        3667063LL,   1833646LL,   916837LL,   458420LL,   229210LL,   114605LL,
        57303LL,     28651LL,     14326LL,    7163LL,     3581LL,     1791LL,
        895LL,       448LL,       224LL,      112LL,      56LL,       28LL,
        14LL,        7LL,         3LL,        2LL
    };
    // CORDIC 增益 K = prod(1/sqrt(1 + 2^(-2i))) * 2^30 = 652032874
    int64_t x = 652032874LL;
    int64_t y = 0;
    int64_t z = static_cast<int64_t>(rem) << 12;

    for (int i = 0; i < 28; ++i) {
        const int64_t dx = x >> i;
        const int64_t dy = y >> i;
        if (z >= 0) {
            x -= dy;
            y += dx;
            z -= kAtanQ12Mdeg[i];
        } else {
            x += dy;
            y -= dx;
            z += kAtanQ12Mdeg[i];
        }
    }

    switch (quad & 3) {
        case 0: out_cos = x;  out_sin = y;  break;
        case 1: out_cos = -y; out_sin = x;  break;
        case 2: out_cos = -x; out_sin = -y; break;
        default: out_cos = y; out_sin = -x; break;
    }
}

inline int64_t Abs64(int64_t v) noexcept { return v < 0 ? -v : v; }

inline __int128 Abs128(__int128 v) noexcept { return v < 0 ? -v : v; }

inline int64_t MulScaleMm(int64_t v, int32_t scale_permille) noexcept {
    return static_cast<int64_t>((static_cast<__int128>(v) * scale_permille) / 1000);
}

inline Vec3Mm TransformPointMm(const TransformMm& tf, int64_t lx, int64_t ly, int64_t lz) noexcept {
    const int64_t sx = MulScaleMm(lx, tf.scale_permille);
    const int64_t sy = MulScaleMm(ly, tf.scale_permille);
    const int64_t sz = MulScaleMm(lz, tf.scale_permille);
    int64_t c = kQ30, s = 0;
    SinCosQ30(tf.yaw_mdeg, c, s);
    const int64_t rx = static_cast<int64_t>((static_cast<__int128>(sx) * c - static_cast<__int128>(sz) * s) / kQ30);
    const int64_t rz = static_cast<int64_t>((static_cast<__int128>(sx) * s + static_cast<__int128>(sz) * c) / kQ30);
    return {tf.anchor_x_mm + rx, tf.anchor_y_mm + sy, tf.anchor_z_mm + rz};
}

inline ObbMm MakeLeafObb(const TransformMm& tf, const CubeNode& node, const LeafShape& shape) noexcept {
    ObbMm obb;
    obb.center = TransformPointMm(tf, node.local_cx_mm, node.local_cy_mm, node.local_cz_mm);
    obb.hx = std::max<int64_t>(1, MulScaleMm(shape.hx_mm, tf.scale_permille));
    obb.hy = std::max<int64_t>(1, MulScaleMm(shape.hy_mm, tf.scale_permille));
    obb.hz = std::max<int64_t>(1, MulScaleMm(shape.hz_mm, tf.scale_permille));
    int32_t totalYaw = (tf.yaw_mdeg + shape.yaw_mdeg) % 360000;
    if (totalYaw < 0) totalYaw += 360000;
    int64_t c = kQ30, s = 0;
    SinCosQ30(totalYaw, c, s);
    obb.axis[0] = {c, 0, s};
    obb.axis[1] = {0, kQ30, 0};
    obb.axis[2] = {-s, 0, c};
    return obb;
}

inline AabbMm NodeWorldAabb(const TransformMm& tf, const CubeNode& node, int64_t padMm = kAabbSafetyPadMm) noexcept {
    const Vec3Mm c = TransformPointMm(tf, node.local_cx_mm, node.local_cy_mm, node.local_cz_mm);
    const int64_t hs = std::max<int64_t>(1, MulScaleMm(node.half_side_mm, tf.scale_permille));
    int64_t cs = kQ30, sn = 0;
    SinCosQ30(tf.yaw_mdeg, cs, sn);
    // 旋转正方形在 XZ 平面的保守外接半宽 = hs * (|cos| + |sin|) / Q30 + 1
    const int64_t xz = static_cast<int64_t>(
        (static_cast<__int128>(hs) * (Abs64(cs) + Abs64(sn)) + (kQ30 - 1)) / kQ30);
    return {c.x - xz - padMm, c.y - hs - padMm, c.z - xz - padMm,
            c.x + xz + padMm, c.y + hs + padMm, c.z + xz + padMm};
}

inline AabbMm ObbWorldAabb(const ObbMm& o, int64_t padMm = kAabbSafetyPadMm) noexcept {
    auto proj = [&](int dim) -> int64_t {
        int64_t a0 = (dim == 0) ? o.axis[0].x : (dim == 1 ? o.axis[0].y : o.axis[0].z);
        int64_t a1 = (dim == 0) ? o.axis[1].x : (dim == 1 ? o.axis[1].y : o.axis[1].z);
        int64_t a2 = (dim == 0) ? o.axis[2].x : (dim == 1 ? o.axis[2].y : o.axis[2].z);
        __int128 s = static_cast<__int128>(o.hx) * Abs64(a0) +
                     static_cast<__int128>(o.hy) * Abs64(a1) +
                     static_cast<__int128>(o.hz) * Abs64(a2);
        return static_cast<int64_t>((s + (kQ30 - 1)) / kQ30);
    };
    const int64_t ex = proj(0), ey = proj(1), ez = proj(2);
    return {o.center.x - ex - padMm, o.center.y - ey - padMm, o.center.z - ez - padMm,
            o.center.x + ex + padMm, o.center.y + ey + padMm, o.center.z + ez + padMm};
}

inline AabbMm ComputeTreeWorldAabb(const TransformMm& tf, const CubeTree& tree) noexcept {
    if (tree.nodes.empty()) {
        return {tf.anchor_x_mm, tf.anchor_y_mm, tf.anchor_z_mm,
                tf.anchor_x_mm, tf.anchor_y_mm, tf.anchor_z_mm};
    }
    bool init = false;
    AabbMm out{};
    for (const auto& n : tree.nodes) {
        if (n.child_count > 0) continue;
        AabbMm leafBox;
        if (n.shape_type == static_cast<uint8_t>(ShapeType::Sphere)) {
            Vec3Mm c = TransformPointMm(tf, n.local_cx_mm, n.local_cy_mm, n.local_cz_mm);
            int64_t r = std::max<int64_t>(1, MulScaleMm(tree.shapes[n.shape_idx].hx_mm, tf.scale_permille));
            leafBox = {c.x - r - kAabbSafetyPadMm, c.y - r - kAabbSafetyPadMm, c.z - r - kAabbSafetyPadMm,
                       c.x + r + kAabbSafetyPadMm, c.y + r + kAabbSafetyPadMm, c.z + r + kAabbSafetyPadMm};
        } else {
            leafBox = ObbWorldAabb(MakeLeafObb(tf, n, tree.shapes[n.shape_idx]), kAabbSafetyPadMm);
        }
        if (!init) { out = leafBox; init = true; }
        else {
            out.min_x = std::min(out.min_x, leafBox.min_x);
            out.min_y = std::min(out.min_y, leafBox.min_y);
            out.min_z = std::min(out.min_z, leafBox.min_z);
            out.max_x = std::max(out.max_x, leafBox.max_x);
            out.max_y = std::max(out.max_y, leafBox.max_y);
            out.max_z = std::max(out.max_z, leafBox.max_z);
        }
    }
    return init ? out : NodeWorldAabb(tf, tree.nodes[0], kAabbSafetyPadMm);
}

// 15 轴纯整数 OBB-OBB SAT（Q30 轴 + __int128 点积，零浮点）
inline bool TestObbObbSat15(const ObbMm& a, const ObbMm& b) noexcept {
    const Vec3Mm t = {b.center.x - a.center.x, b.center.y - a.center.y, b.center.z - a.center.z};
    const int64_t ae[3] = {a.hx, a.hy, a.hz};
    const int64_t be[3] = {b.hx, b.hy, b.hz};

    auto dotQ = [](const Vec3Mm& u, const Vec3Mm& v) -> __int128 {
        return static_cast<__int128>(u.x) * v.x +
               static_cast<__int128>(u.y) * v.y +
               static_cast<__int128>(u.z) * v.z;
    };

    // 测试任意分离轴 L（单位缩放为 Q30 或 Q60，自动按投影量纲统一比较）
    auto testAxis = [&](const Vec3Mm& L, bool isCross) -> bool {
        if (L.x == 0 && L.y == 0 && L.z == 0) return true;  // 平行轴退化，跳过
        const __int128 dist = Abs128(dotQ(t, L));
        __int128 ra = 0, rb = 0;
        for (int i = 0; i < 3; ++i) {
            ra += static_cast<__int128>(ae[i]) * (Abs128(dotQ(a.axis[i], L)) / kQ30);
            rb += static_cast<__int128>(be[i]) * (Abs128(dotQ(b.axis[i], L)) / kQ30);
        }
        // isCross 时 L 为 Q30 级（先右移 Q30 归一化），保证 dist 与 ra+rb 同量纲且无溢出
        (void)isCross;
        return dist <= ra + rb;
    };

    // 1..6: A 的 3 轴与 B 的 3 轴
    for (int i = 0; i < 3; ++i) if (!testAxis(a.axis[i], false)) return false;
    for (int i = 0; i < 3; ++i) if (!testAxis(b.axis[i], false)) return false;

    // 7..15: 9 条叉乘轴 (a.axis[i] x b.axis[j]) / kQ30
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            const auto& u = a.axis[i];
            const auto& v = b.axis[j];
            Vec3Mm cross{
                static_cast<int64_t>((static_cast<__int128>(u.y) * v.z - static_cast<__int128>(u.z) * v.y) / kQ30),
                static_cast<int64_t>((static_cast<__int128>(u.z) * v.x - static_cast<__int128>(u.x) * v.z) / kQ30),
                static_cast<int64_t>((static_cast<__int128>(u.x) * v.y - static_cast<__int128>(u.y) * v.x) / kQ30),
            };
            if (!testAxis(cross, true)) return false;
        }
    }
    return true;
}

inline bool TestSphereObb(const Vec3Mm& sc, int64_t rMm, const ObbMm& o) noexcept {
    const Vec3Mm d = {sc.x - o.center.x, sc.y - o.center.y, sc.z - o.center.z};
    const int64_t ext[3] = {o.hx, o.hy, o.hz};
    __int128 distSq = 0;
    for (int i = 0; i < 3; ++i) {
        int64_t proj = static_cast<int64_t>(
            (static_cast<__int128>(d.x) * o.axis[i].x +
             static_cast<__int128>(d.y) * o.axis[i].y +
             static_cast<__int128>(d.z) * o.axis[i].z) / kQ30);
        int64_t over = 0;
        if (proj < -ext[i]) over = -ext[i] - proj;
        else if (proj > ext[i]) over = proj - ext[i];
        distSq += static_cast<__int128>(over) * over;
    }
    return distSq <= static_cast<__int128>(rMm) * rMm;
}

inline bool TestSphereSphere(const Vec3Mm& a, int64_t ra, const Vec3Mm& b, int64_t rb) noexcept {
    const __int128 dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    const __int128 rs = static_cast<__int128>(ra) + rb;
    return dx * dx + dy * dy + dz * dz <= rs * rs;
}

// 整数 Slab TOI：动态轴对齐盒（半长 dynH）沿 start->end 连续扫掠对抗静态 OBB（Minkowski 外扩保守半径），
// 返回是否命中及最早命中时间 toi_q30 in [0, kQ30]。
inline bool SweepAabbAgainstObbToi(const Vec3Mm& start, const Vec3Mm& end,
                                   const Vec3Mm& dynHalf, const ObbMm& obb,
                                   int64_t& out_toi_q30) noexcept {
    const Vec3Mm ds = {start.x - obb.center.x, start.y - obb.center.y, start.z - obb.center.z};
    const Vec3Mm mv = {end.x - start.x, end.y - start.y, end.z - start.z};
    const int64_t ext[3] = {obb.hx, obb.hy, obb.hz};

    int64_t tMin = 0;
    int64_t tMax = kQ30;

    for (int i = 0; i < 3; ++i) {
        const auto& ax = obb.axis[i];
        // 将动态盒半长投影到 obb.axis[i] 上做精确 Minkowski 扩张
        const int64_t pad = static_cast<int64_t>(
            (static_cast<__int128>(dynHalf.x) * Abs64(ax.x) +
             static_cast<__int128>(dynHalf.y) * Abs64(ax.y) +
             static_cast<__int128>(dynHalf.z) * Abs64(ax.z) + (kQ30 - 1)) / kQ30);
        const int64_t slabH = ext[i] + pad;
        const int64_t p0 = static_cast<int64_t>(
            (static_cast<__int128>(ds.x) * ax.x + static_cast<__int128>(ds.y) * ax.y +
             static_cast<__int128>(ds.z) * ax.z) / kQ30);
        const int64_t dp = static_cast<int64_t>(
            (static_cast<__int128>(mv.x) * ax.x + static_cast<__int128>(mv.y) * ax.y +
             static_cast<__int128>(mv.z) * ax.z) / kQ30);

        if (dp == 0) {
            if (p0 < -slabH || p0 > slabH) return false;
            continue;
        }
        int64_t t0, t1;
        if (dp > 0) {
            t0 = static_cast<int64_t>((static_cast<__int128>(-slabH - p0) * kQ30) / dp);
            t1 = static_cast<int64_t>((static_cast<__int128>(slabH - p0) * kQ30) / dp);
        } else {
            t0 = static_cast<int64_t>((static_cast<__int128>(slabH - p0) * kQ30) / dp);
            t1 = static_cast<int64_t>((static_cast<__int128>(-slabH - p0) * kQ30) / dp);
        }
        if (t0 > tMin) tMin = t0;
        if (t1 < tMax) tMax = t1;
        if (tMin > tMax) return false;
    }
    if (tMax < 0 || tMin > kQ30) return false;
    out_toi_q30 = std::clamp<int64_t>(tMin, 0, kQ30);
    return true;
}

// 静态查询或连续扫掠查询对抗单栋建筑 CubeTree（0→7 逐级早退：资格 -> 树节点 AABB -> 叶子 OBB SAT / Slab TOI）
inline ContactResult SweepDynamicBoxAgainstTree(uint64_t tick, uint64_t dynId, uint8_t dynLayer, uint32_t dynMask,
                                                const Vec3Mm& start, const Vec3Mm& end, const Vec3Mm& dynHalf,
                                                uint64_t bldId, const TransformMm& bldTf, const CubeTree& tree) noexcept {
    ContactResult best;
    best.tick = tick;
    best.entity_a = dynId;
    best.entity_b = bldId;
    if (tree.nodes.empty()) return best;

    const AabbMm sweptBox{
        std::min(start.x, end.x) - dynHalf.x - kAabbSafetyPadMm,
        std::min(start.y, end.y) - dynHalf.y - kAabbSafetyPadMm,
        std::min(start.z, end.z) - dynHalf.z - kAabbSafetyPadMm,
        std::max(start.x, end.x) + dynHalf.x + kAabbSafetyPadMm,
        std::max(start.y, end.y) + dynHalf.y + kAabbSafetyPadMm,
        std::max(start.z, end.z) + dynHalf.z + kAabbSafetyPadMm,
    };
    const int64_t moveMax = std::max({Abs64(end.x - start.x), Abs64(end.y - start.y), Abs64(end.z - start.z)});
    const int64_t minHalf = std::min({dynHalf.x, dynHalf.y, dynHalf.z});
    const bool useSweep = (moveMax > 0 && (moveMax > minHalf || moveMax > 0));

    ObbMm endBox;
    endBox.center = end;
    endBox.hx = dynHalf.x; endBox.hy = dynHalf.y; endBox.hz = dynHalf.z;

    uint16_t stack[64];
    int sp = 0;
    stack[sp++] = 0;

    while (sp > 0) {
        const uint16_t nid = stack[--sp];
        const CubeNode& n = tree.nodes[nid];
        if ((n.flags & kVisualOnly) && !(n.flags & (kSolid | kTrigger))) continue;
        if (!sweptBox.Overlaps(NodeWorldAabb(bldTf, n, kAabbSafetyPadMm))) continue;

        if (n.child_count > 0) {
            for (uint16_t k = 0; k < n.child_count && sp < 64; ++k) {
                stack[sp++] = static_cast<uint16_t>(n.first_child + k);
            }
            continue;
        }
        // 叶子层掩码资格过滤
        if (((dynMask & (1u << n.layer)) == 0u) || ((n.mask & (1u << dynLayer)) == 0u)) continue;

        if (n.shape_type == static_cast<uint8_t>(ShapeType::Sphere)) {
            const Vec3Mm sc = TransformPointMm(bldTf, n.local_cx_mm, n.local_cy_mm, n.local_cz_mm);
            const int64_t sr = std::max<int64_t>(1, MulScaleMm(tree.shapes[n.shape_idx].hx_mm, bldTf.scale_permille));
            if (TestSphereObb(sc, sr, endBox)) {
                best.hit = true;
                best.node_id_b = nid;
                best.toi_q30 = std::min<int64_t>(best.toi_q30, kQ30);
            }
        } else {
            const ObbMm leafObb = MakeLeafObb(bldTf, n, tree.shapes[n.shape_idx]);
            if (useSweep) {
                int64_t toi = kQ30;
                if (SweepAabbAgainstObbToi(start, end, dynHalf, leafObb, toi)) {
                    if (!best.hit || toi < best.toi_q30) {
                        best.hit = true;
                        best.node_id_b = nid;
                        best.toi_q30 = toi;
                    }
                }
            } else if (TestObbObbSat15(endBox, leafObb)) {
                best.hit = true;
                best.node_id_b = nid;
                best.toi_q30 = 0;
                return best;
            }
        }
    }
    return best;
}

// 宽相确定性配对：静静跳过，所有有效配对按 (min(idA,idB), max(idA,idB)) 升序去重稳定排序
inline std::vector<std::pair<uint64_t, uint64_t>> BuildSortedPairs(const std::vector<BroadPhaseBody>& bodies) {
    std::vector<std::pair<uint64_t, uint64_t>> pairs;
    for (size_t i = 0; i < bodies.size(); ++i) {
        for (size_t j = i + 1; j < bodies.size(); ++j) {
            const auto& a = bodies[i];
            const auto& b = bodies[j];
            if (a.is_static && b.is_static) continue;  // 静态-静态永不配对
            if (((a.mask & (1u << b.layer)) == 0u) || ((b.mask & (1u << a.layer)) == 0u)) continue;
            if (!a.aabb.Overlaps(b.aabb)) continue;
            uint64_t lo = std::min(a.entity_id, b.entity_id);
            uint64_t hi = std::max(a.entity_id, b.entity_id);
            pairs.emplace_back(lo, hi);
        }
    }
    std::sort(pairs.begin(), pairs.end());
    pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
    return pairs;
}

}  // namespace core
}  // namespace xyzt
