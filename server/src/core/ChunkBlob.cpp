#include "ChunkBlob.h"

#include "ChunkKey.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace xyzt {
namespace core {

namespace {

inline void WriteU16LE(uint8_t* dst, uint16_t v) noexcept {
    dst[0] = static_cast<uint8_t>(v & 0xFFU);
    dst[1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
}

inline void WriteU32LE(uint8_t* dst, uint32_t v) noexcept {
    dst[0] = static_cast<uint8_t>(v & 0xFFU);
    dst[1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
    dst[2] = static_cast<uint8_t>((v >> 16U) & 0xFFU);
    dst[3] = static_cast<uint8_t>((v >> 24U) & 0xFFU);
}

inline void WriteU48LE(uint8_t* dst, uint64_t v) noexcept {
    dst[0] = static_cast<uint8_t>(v & 0xFFU);
    dst[1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
    dst[2] = static_cast<uint8_t>((v >> 16U) & 0xFFU);
    dst[3] = static_cast<uint8_t>((v >> 24U) & 0xFFU);
    dst[4] = static_cast<uint8_t>((v >> 32U) & 0xFFU);
    dst[5] = static_cast<uint8_t>((v >> 40U) & 0xFFU);
}

inline uint16_t ReadU16LE(const uint8_t* src) noexcept {
    return static_cast<uint16_t>(src[0]) |
           (static_cast<uint16_t>(src[1]) << 8U);
}

inline uint32_t ReadU32LE(const uint8_t* src) noexcept {
    return static_cast<uint32_t>(src[0]) |
           (static_cast<uint32_t>(src[1]) << 8U) |
           (static_cast<uint32_t>(src[2]) << 16U) |
           (static_cast<uint32_t>(src[3]) << 24U);
}

inline uint64_t ReadU48LE(const uint8_t* src) noexcept {
    return static_cast<uint64_t>(src[0]) |
           (static_cast<uint64_t>(src[1]) << 8U) |
           (static_cast<uint64_t>(src[2]) << 16U) |
           (static_cast<uint64_t>(src[3]) << 24U) |
           (static_cast<uint64_t>(src[4]) << 32U) |
           (static_cast<uint64_t>(src[5]) << 40U);
}

inline void AppendUleb128(std::vector<uint8_t>& dst, uint64_t v) {
    do {
        uint8_t byte = static_cast<uint8_t>(v & 0x7FU);
        v >>= 7U;
        if (v != 0U) {
            byte |= 0x80U;
        }
        dst.push_back(byte);
    } while (v != 0U);
}

inline bool ReadUleb128(const uint8_t* data, size_t len, size_t& pos, uint64_t& out) noexcept {
    out = 0;
    unsigned shift = 0;
    while (pos < len) {
        const uint8_t byte = data[pos++];
        if (shift == 63U && (byte & 0xFEU) != 0U) {
            return false;  // uint64 overflow
        }
        out |= static_cast<uint64_t>(byte & 0x7FU) << shift;
        if ((byte & 0x80U) == 0U) {
            return true;
        }
        shift += 7U;
        if (shift > 63U) {
            return false;
        }
    }
    return false;  // truncated varint
}

inline size_t PaletteIndexBytes(uint8_t palette_bits, size_t n) noexcept {
    switch (palette_bits) {
        case 0:
            return 0;
        case 4:
            return (n + 1U) / 2U;
        case 8:
            return n;
        case 16:
            return n * 2U;
        default:
            return 0;
    }
}

inline bool IsValidPaletteBits(uint8_t bits) noexcept {
    return bits == 0U || bits == 4U || bits == 8U || bits == 16U;
}

inline void SetErr(std::string* err, const char* msg) {
    if (err != nullptr) {
        *err = msg;
    }
}

}  // namespace

bool ParseChunkBlobHeader(const uint8_t* data,
                          size_t len,
                          ChunkBlobHeader& out_header,
                          std::string* err) {
    if (data == nullptr || len < sizeof(ChunkBlobHeader)) {
        SetErr(err, "ChunkBlob truncated: smaller than 16-byte header");
        return false;
    }
    out_header.blob_version = data[0];
    out_header.palette_bits = data[1];
    out_header.flags = ReadU16LE(data + 2);
    out_header.object_count = ReadU32LE(data + 4);
    out_header.palette_count = ReadU16LE(data + 8);
    out_header.reserved = ReadU16LE(data + 10);
    out_header.openvdb_ext_offset = ReadU32LE(data + 12);

    if (out_header.blob_version != kChunkBlobVersion1) {
        SetErr(err, "ChunkBlob unsupported blob_version");
        return false;
    }
    if (!IsValidPaletteBits(out_header.palette_bits)) {
        SetErr(err, "ChunkBlob invalid palette_bits (must be 0, 4, 8, or 16)");
        return false;
    }
    if (out_header.object_count > 0 && out_header.palette_count == 0) {
        SetErr(err, "ChunkBlob has objects but palette_count is 0");
        return false;
    }
    return true;
}

bool EncodeChunkBlobV1(const std::vector<ChunkObjectRecord>& objects,
                       std::vector<uint8_t>& out_blob,
                       std::string* err) {
    out_blob.clear();
    if (objects.size() > static_cast<size_t>(UINT32_MAX)) {
        SetErr(err, "ChunkBlob object_count exceeds uint32_t");
        return false;
    }

    // Sort a local copy ascending by 48-bit Morton code for deterministic layout & binary search.
    std::vector<ChunkObjectRecord> sorted = objects;
    for (auto& obj : sorted) {
        obj.morton48 &= kMorton48Mask;
    }
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const ChunkObjectRecord& a, const ChunkObjectRecord& b) {
                         return a.morton48 < b.morton48;
                     });

    // Build deduplicated template_id palette.
    std::vector<uint32_t> palette;
    std::unordered_map<uint32_t, uint16_t> palette_map;
    std::vector<uint16_t> indices;
    indices.reserve(sorted.size());

    bool has_any_delta = false;
    for (const auto& obj : sorted) {
        if (obj.delta_t != 0U) {
            has_any_delta = true;
        }
        auto it = palette_map.find(obj.template_id);
        if (it == palette_map.end()) {
            if (palette.size() >= 65535U) {
                SetErr(err, "ChunkBlob palette exceeds 65535 unique template_ids");
                return false;
            }
            const auto idx = static_cast<uint16_t>(palette.size());
            palette.push_back(obj.template_id);
            palette_map.emplace(obj.template_id, idx);
            indices.push_back(idx);
        } else {
            indices.push_back(it->second);
        }
    }

    const size_t n = sorted.size();
    const size_t p = palette.size();
    uint8_t palette_bits = 0;
    if (p <= 1U) {
        palette_bits = 0U;
    } else if (p <= 16U) {
        palette_bits = 4U;
    } else if (p <= 256U) {
        palette_bits = 8U;
    } else {
        palette_bits = 16U;
    }

    const size_t palette_bytes = p * 4U;
    const size_t morton_bytes = n * 6U;
    const size_t idx_bytes = PaletteIndexBytes(palette_bits, n);
    const size_t rot_bytes = n * 3U;
    const size_t bitmap_bytes = (n + 7U) / 8U;
    const size_t fixed_total =
        sizeof(ChunkBlobHeader) + palette_bytes + morton_bytes + idx_bytes + rot_bytes + bitmap_bytes;

    out_blob.resize(fixed_total, 0U);
    size_t pos = 0;

    // 1. Header (16 B)
    out_blob[0] = kChunkBlobVersion1;
    out_blob[1] = palette_bits;
    WriteU16LE(out_blob.data() + 2, has_any_delta ? kChunkBlobFlagHasAnyDelta : 0U);
    WriteU32LE(out_blob.data() + 4, static_cast<uint32_t>(n));
    WriteU16LE(out_blob.data() + 8, static_cast<uint16_t>(p));
    WriteU16LE(out_blob.data() + 10, 0U);
    WriteU32LE(out_blob.data() + 12, 0U);
    pos += sizeof(ChunkBlobHeader);

    // 2. Palette (4 * P B)
    for (size_t i = 0; i < p; ++i) {
        WriteU32LE(out_blob.data() + pos + i * 4U, palette[i]);
    }
    pos += palette_bytes;

    // 3. morton48[N] (6 * N B)
    for (size_t i = 0; i < n; ++i) {
        WriteU48LE(out_blob.data() + pos + i * 6U, sorted[i].morton48);
    }
    pos += morton_bytes;

    // 4. palette_idx[N] (byte-aligned 0/4/8/16 bit)
    if (palette_bits == 4U) {
        for (size_t i = 0; i < n; ++i) {
            const uint8_t nib = static_cast<uint8_t>(indices[i] & 0x0FU);
            if ((i & 1U) == 0U) {
                out_blob[pos + (i >> 1U)] = nib;
            } else {
                out_blob[pos + (i >> 1U)] |= static_cast<uint8_t>(nib << 4U);
            }
        }
    } else if (palette_bits == 8U) {
        for (size_t i = 0; i < n; ++i) {
            out_blob[pos + i] = static_cast<uint8_t>(indices[i]);
        }
    } else if (palette_bits == 16U) {
        for (size_t i = 0; i < n; ++i) {
            WriteU16LE(out_blob.data() + pos + i * 2U, indices[i]);
        }
    }
    pos += idx_bytes;

    // 5. rot_scale_state[N] (3 * N B: yaw_u16 LE + scale_state)
    for (size_t i = 0; i < n; ++i) {
        WriteU16LE(out_blob.data() + pos + i * 3U, sorted[i].yaw_u16);
        out_blob[pos + i * 3U + 2U] = sorted[i].scale_state;
    }
    pos += rot_bytes;

    // 6. has_delta bitmap (ceil(N/8) B) + 7. delta_t_varint (only for set bits)
    if (has_any_delta) {
        uint8_t* bitmap = out_blob.data() + pos;
        for (size_t i = 0; i < n; ++i) {
            if (sorted[i].delta_t != 0U) {
                bitmap[i >> 3U] |= static_cast<uint8_t>(1U << (i & 7U));
            }
        }
        for (size_t i = 0; i < n; ++i) {
            if (sorted[i].delta_t != 0U) {
                AppendUleb128(out_blob, sorted[i].delta_t);
            }
        }
    }

    return true;
}

bool DecodeChunkBlobV1(const uint8_t* data,
                       size_t len,
                       std::vector<ChunkObjectRecord>& out_objects,
                       ChunkBlobHeader* out_header,
                       std::string* err) {
    out_objects.clear();
    ChunkBlobHeader hdr{};
    if (!ParseChunkBlobHeader(data, len, hdr, err)) {
        return false;
    }

    const size_t n = hdr.object_count;
    const size_t p = hdr.palette_count;
    const size_t palette_bytes = p * 4U;
    const size_t morton_bytes = n * 6U;
    const size_t idx_bytes = PaletteIndexBytes(hdr.palette_bits, n);
    const size_t rot_bytes = n * 3U;
    const size_t bitmap_bytes = (n + 7U) / 8U;

    const size_t fixed_total =
        sizeof(ChunkBlobHeader) + palette_bytes + morton_bytes + idx_bytes + rot_bytes + bitmap_bytes;
    if (fixed_total > len) {
        SetErr(err, "ChunkBlob truncated: body smaller than fixed SoA sections");
        return false;
    }

    size_t pos = sizeof(ChunkBlobHeader);

    std::vector<uint32_t> palette(p);
    for (size_t i = 0; i < p; ++i) {
        palette[i] = ReadU32LE(data + pos + i * 4U);
    }
    pos += palette_bytes;

    const uint8_t* morton_ptr = data + pos;
    pos += morton_bytes;

    const uint8_t* idx_ptr = data + pos;
    pos += idx_bytes;

    const uint8_t* rot_ptr = data + pos;
    pos += rot_bytes;

    const uint8_t* bitmap_ptr = data + pos;
    pos += bitmap_bytes;

    out_objects.resize(n);
    for (size_t i = 0; i < n; ++i) {
        ChunkObjectRecord& obj = out_objects[i];
        obj.morton48 = ReadU48LE(morton_ptr + i * 6U);

        uint16_t pidx = 0;
        if (hdr.palette_bits == 0U) {
            pidx = 0;
        } else if (hdr.palette_bits == 4U) {
            const uint8_t packed = idx_ptr[i >> 1U];
            pidx = static_cast<uint16_t>((i & 1U) == 0U ? (packed & 0x0FU) : (packed >> 4U));
        } else if (hdr.palette_bits == 8U) {
            pidx = idx_ptr[i];
        } else {
            pidx = ReadU16LE(idx_ptr + i * 2U);
        }

        if (pidx >= p) {
            SetErr(err, "ChunkBlob palette index out of range");
            out_objects.clear();
            return false;
        }
        obj.template_id = palette[pidx];
        obj.yaw_u16 = ReadU16LE(rot_ptr + i * 3U);
        obj.scale_state = rot_ptr[i * 3U + 2U];
        obj.delta_t = 0;
    }

    // O(1) fast path when kChunkBlobFlagHasAnyDelta is clear.
    if ((hdr.flags & kChunkBlobFlagHasAnyDelta) != 0U) {
        for (size_t i = 0; i < n; ++i) {
            if ((bitmap_ptr[i >> 3U] & static_cast<uint8_t>(1U << (i & 7U))) != 0U) {
                uint64_t dt = 0;
                if (!ReadUleb128(data, len, pos, dt)) {
                    SetErr(err, "ChunkBlob truncated or invalid delta_t varint");
                    out_objects.clear();
                    return false;
                }
                out_objects[i].delta_t = dt;
            }
        }
    }

    if (out_header != nullptr) {
        *out_header = hdr;
    }
    return true;
}

bool BinarySearchMorton48(const uint8_t* blob_data,
                          size_t blob_len,
                          uint64_t target_morton48,
                          size_t& out_index) {
    ChunkBlobHeader hdr{};
    if (!ParseChunkBlobHeader(blob_data, blob_len, hdr, nullptr)) {
        return false;
    }
    const size_t n = hdr.object_count;
    if (n == 0) {
        return false;
    }
    const size_t morton_off = sizeof(ChunkBlobHeader) + static_cast<size_t>(hdr.palette_count) * 4U;
    const size_t morton_end = morton_off + n * 6U;
    if (morton_end > blob_len) {
        return false;
    }

    target_morton48 &= kMorton48Mask;
    const uint8_t* base = blob_data + morton_off;

    size_t lo = 0;
    size_t hi = n;
    while (lo < hi) {
        const size_t mid = lo + ((hi - lo) >> 1U);
        const uint64_t cur = ReadU48LE(base + mid * 6U);
        if (cur < target_morton48) {
            lo = mid + 1U;
        } else {
            hi = mid;
        }
    }

    if (lo < n && ReadU48LE(base + lo * 6U) == target_morton48) {
        out_index = lo;
        return true;
    }
    return false;
}

}  // namespace core
}  // namespace xyzt
