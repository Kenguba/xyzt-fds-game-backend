#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace xyzt {
namespace core {

constexpr uint8_t kChunkBlobVersion1 = 1U;
constexpr uint16_t kChunkBlobFlagHasAnyDelta = 0x0001U;

// Fixed 16-byte ChunkBlob v1 header (little-endian, naturally aligned).
struct ChunkBlobHeader {
    uint8_t blob_version = kChunkBlobVersion1;
    uint8_t palette_bits = 0;         // {0, 4, 8, 16}
    uint16_t flags = 0;               // bit0: 1 if any object has delta_t != 0
    uint32_t object_count = 0;        // N
    uint16_t palette_count = 0;       // P
    uint16_t reserved = 0;            // 0
    uint32_t openvdb_ext_offset = 0;  // reserved for OpenVDB extension; v1 always 0
};

static_assert(sizeof(ChunkBlobHeader) == 16, "ChunkBlobHeader must be 16 bytes");

struct ChunkObjectRecord {
    uint64_t morton48 = 0;     // lower 48 bits: local 64m mm 3D Morton code
    uint32_t template_id = 0;  // template / asset ID
    uint16_t yaw_u16 = 0;      // yaw-only [0, 360) quantized to 0..65535
    uint8_t scale_state = 0;   // packed scale & state byte
    uint64_t delta_t = 0;      // offset relative to chunk base_t (0 = shares base_t)
};

// Encode objects into ChunkBlob v1 SoA binary format:
//   [16B ChunkBlobHeader]
//   [4*P B template_ids]
//   [6*N B morton48 (sorted ascending)]
//   [palette_idx: 0 | ceil(N/2) | N | 2*N B]
//   [3*N B rot_scale_state (yaw_u16 LE + scale_state)]
//   [ceil(N/8) B has_delta bitmap]
//   [unsigned LEB128 delta_t for objects with has_delta bit == 1]
bool EncodeChunkBlobV1(const std::vector<ChunkObjectRecord>& objects,
                       std::vector<uint8_t>& out_blob,
                       std::string* err = nullptr);

// Decode ChunkBlob v1 payload with full bounds checking and O(1) zero-delta fast path.
bool DecodeChunkBlobV1(const uint8_t* data,
                       size_t len,
                       std::vector<ChunkObjectRecord>& out_objects,
                       ChunkBlobHeader* out_header = nullptr,
                       std::string* err = nullptr);

// Parse and validate only the 16-byte ChunkBlobHeader.
bool ParseChunkBlobHeader(const uint8_t* data,
                          size_t len,
                          ChunkBlobHeader& out_header,
                          std::string* err = nullptr);

// Zero-allocation binary search for target_morton48 inside an encoded ChunkBlob v1.
// Returns true if found and writes the first matching object index to out_index.
bool BinarySearchMorton48(const uint8_t* blob_data,
                          size_t blob_len,
                          uint64_t target_morton48,
                          size_t& out_index);

}  // namespace core
}  // namespace xyzt
