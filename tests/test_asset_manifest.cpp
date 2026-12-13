// tests/test_asset_manifest.cpp — Batch 3C 模型资产哈希缓存与内容寻址下载单元测试
#include <sys/socket.h>
#include <unistd.h>

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "db/Database.h"
#include "modules/asset/AssetModule.h"
#include "net/HttpServer.h"
#include "util/Crypto.h"

namespace fs = std::filesystem;

static std::string WriteBlob(const std::string& dir, const std::string& content, const std::string& fmt) {
  std::string sha = crypto::Sha256Hex(content);
  std::string fp = asset::BlobFilePath(dir, sha, fmt);
  fs::create_directories(fs::path(fp).parent_path());
  std::ofstream f(fp, std::ios::binary);
  f.write(content.data(), static_cast<std::streamsize>(content.size()));
  f.close();
  return sha;
}

static void TestHashVerifyAndSecurity() {
  const std::string dir = "/tmp/xyzt_test_batch3c_" + std::to_string(getpid());
  fs::remove_all(dir);
  const std::string body = "GLB_MOCK_PAYLOAD_V1";
  const std::string sha = WriteBlob(dir, body, "glb");

  // 1. 合法文件校验通过
  uint64_t sz = 0;
  assert(asset::IsHex64Lower(sha));
  assert(!asset::IsHex64Lower("ABCDEF" + sha.substr(6)));  // 拒绝大写
  assert(asset::IsAllowedFormat("glb") && asset::IsAllowedFormat("ktx2"));
  assert(!asset::IsAllowedFormat("exe") && !asset::IsAllowedFormat("../glb"));
  assert(asset::VerifyFileSha256(asset::BlobFilePath(dir, sha, "glb"), sha, sz));
  assert(sz == body.size());

  // 2. 文件不存在或篡改 -> VerifyFileSha256 拒绝（对应条件 1 & 验收 #4）
  assert(!asset::VerifyFileSha256(asset::BlobFilePath(dir, sha, "ktx2"), sha, sz));
  {
    std::ofstream f(asset::BlobFilePath(dir, sha, "glb"), std::ios::binary | std::ios::trunc);
    f << "TAMPERED_BYTES_XXXX";
  }
  assert(!asset::VerifyFileSha256(asset::BlobFilePath(dir, sha, "glb"), sha, sz));
  fs::remove_all(dir);
  std::printf("[PASS] Group 1: SHA-256 verify, format whitelist, missing/tampered file rejection\n");
}

static void TestDepsJsonValidation() {
  const std::string dir = "/tmp/xyzt_test_batch3c_deps_" + std::to_string(getpid());
  fs::remove_all(dir);
  const std::string tex = "KTX2_ALBEDO_DATA_12345";
  const std::string sha = WriteBlob(dir, tex, "ktx2");

  // 1. 合法 1 层扁平 deps
  const std::string good = "[{\"role\":\"albedo\",\"sha256\":\"" + sha +
                           "\",\"size_bytes\":" + std::to_string(tex.size()) + ",\"format\":\"ktx2\"}]";
  std::string norm;
  assert(asset::ValidateDepsJson(good, dir, "https://cdn.example.com", norm));
  assert(norm.find("https://cdn.example.com/api/assets/blob/" + sha + ".ktx2") != std::string::npos);

  // 2. size_bytes 错报 / 缺失文件 / 非法后缀 / 超 32 项全部拒绝（条件 1 & 2）
  const std::string badSz = "[{\"role\":\"albedo\",\"sha256\":\"" + sha + "\",\"size_bytes\":999,\"format\":\"ktx2\"}]";
  assert(!asset::ValidateDepsJson(badSz, dir, "", norm));
  const std::string badFmt = "[{\"role\":\"albedo\",\"sha256\":\"" + sha + "\",\"size_bytes\":" +
                             std::to_string(tex.size()) + ",\"format\":\"sh\"}]";
  assert(!asset::ValidateDepsJson(badFmt, dir, "", norm));
  std::string tooMany = "[";
  for (size_t i = 0; i < asset::kMaxAssetDeps + 1; ++i) {
    if (i) tooMany += ',';
    tooMany += "{\"role\":\"r" + std::to_string(i) + "\",\"sha256\":\"" + sha +
               "\",\"size_bytes\":" + std::to_string(tex.size()) + ",\"format\":\"ktx2\"}";
  }
  tooMany += ']';
  assert(!asset::ValidateDepsJson(tooMany, dir, "", norm));

  fs::remove_all(dir);
  std::printf("[PASS] Group 2: deps_json flat structure, file/hash/size check, and 32-item cap\n");
}

static void TestManifestFilterEtagAndVersionBump() {
  const std::string dir = "/tmp/xyzt_test_batch3c_man_" + std::to_string(getpid());
  fs::remove_all(dir);
  const std::string m1v1 = "MODEL_101_V1";
  const std::string m1v2 = "MODEL_101_V2_UPDATED";
  const std::string m2v1 = "MODEL_102_V1";
  const std::string s1v1 = WriteBlob(dir, m1v1, "glb");
  const std::string s1v2 = WriteBlob(dir, m1v2, "glb");
  const std::string s2v1 = WriteBlob(dir, m2v1, "glb");
  const std::string missingSha = crypto::Sha256Hex("NEVER_WRITTEN_TO_DISK");

  std::vector<ModelAssetRecord> rows = {
      {101, 0, 1, s1v1, "glb", "/api/assets/blob/" + s1v1 + ".glb", "[]", (long long)m1v1.size()},
      {102, 0, 1, s2v1, "glb", "/api/assets/blob/" + s2v1 + ".glb", "[]", (long long)m2v1.size()},
      {103, 0, 1, missingSha, "glb", "/api/assets/blob/" + missingSha + ".glb", "[]", 12},
  };
  std::string j1, e1, j1b, e1b;
  asset::BuildManifestJson(rows, dir, "", j1, e1);
  asset::BuildManifestJson(rows, dir, "", j1b, e1b);
  assert(e1 == e1b);
  assert(asset::EtagMatches("\"" + e1 + "\"", e1));
  assert(j1.find("\"template_id\":101") != std::string::npos);
  assert(j1.find("\"template_id\":102") != std::string::npos);
  assert(j1.find("\"template_id\":103") == std::string::npos);  // 无文件资产不下发（条件 1）

  // 换版只换 template 101 哈希，102 哈希保持不变（验收 #3）
  rows[0].version = 2;
  rows[0].sha256 = s1v2;
  rows[0].sizeBytes = (long long)m1v2.size();
  std::string j2, e2;
  asset::BuildManifestJson(rows, dir, "", j2, e2);
  assert(e2 != e1);
  assert(j2.find(s1v2) != std::string::npos && j2.find(s2v1) != std::string::npos);

  fs::remove_all(dir);
  std::printf("[PASS] Group 3: manifest filters missing files, ETag/304 match, and version bump\n");
}

static void TestHttpStreamSlowClientAnd304() {
  const std::string dir = "/tmp/xyzt_test_batch3c_stream_" + std::to_string(getpid());
  fs::remove_all(dir);
  // 192 KiB > 3 个 64 KiB 分块，验证流式多块发送 + 慢速读端不断流（条件 3）
  std::string big(196608, '\0');
  for (size_t i = 0; i < big.size(); ++i) big[i] = static_cast<char>((i * 31) & 0xFF);
  const std::string sha = WriteBlob(dir, big, "glb");
  const std::string fp = asset::BlobFilePath(dir, sha, "glb");

  int sv[2] = {-1, -1};
  assert(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
  std::thread sender([&]() {
    const std::string hdrs = "ETag: \"" + sha + "\"\r\nCache-Control: public, max-age=31536000, immutable\r\n";
    bool ok = HttpStreamFile(sv[0], fp, "model/gltf-binary", hdrs, asset::kMaxAssetBytes);
    assert(ok);
    ::close(sv[0]);
  });
  std::string recvAll;
  char buf[4096];
  while (true) {
    ssize_t n = ::recv(sv[1], buf, sizeof(buf), 0);
    if (n <= 0) break;
    recvAll.append(buf, static_cast<size_t>(n));
    ::usleep(500);  // 模拟慢速客户端逐块消费
  }
  ::close(sv[1]);
  sender.join();
  size_t sep = recvAll.find("\r\n\r\n");
  assert(sep != std::string::npos);
  std::string head = recvAll.substr(0, sep), body = recvAll.substr(sep + 4);
  assert(head.find("200 OK") != std::string::npos);
  assert(head.find("ETag: \"" + sha + "\"") != std::string::npos);
  assert(head.find("immutable") != std::string::npos);
  assert(body.size() == big.size() && crypto::Sha256Hex(body) == sha);

  // 验证 304 Not Modified 与 CORS If-None-Match / Expose-Headers: ETag
  assert(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
  HttpReplyEx(sv[0], 304, "application/json", "", "ETag: \"abc\"\r\n");
  ::close(sv[0]);
  std::string r304;
  while (true) {
    ssize_t n = ::recv(sv[1], buf, sizeof(buf), 0);
    if (n <= 0) break;
    r304.append(buf, static_cast<size_t>(n));
  }
  ::close(sv[1]);
  assert(r304.find("304 Not Modified") != std::string::npos);
  assert(r304.find("If-None-Match") != std::string::npos);
  assert(r304.find("Access-Control-Expose-Headers: ETag") != std::string::npos);

  fs::remove_all(dir);
  std::printf("[PASS] Group 4: HttpStreamFile 192KiB slow-client multi-chunk + 304/ETag/CORS\n");
}

static void TestAssetModuleRoutes() {
  HttpServer http;
  Database db;
  RegisterAssetModule(http, db);
  assert(http.MatchRouteForTest("GET", "/api/assets/manifest") != nullptr);
  assert(http.MatchRouteForTest("GET", "/api/assets/blob/deadbeef.glb") != nullptr);
  assert(http.MatchRouteForTest("POST", "/api/assets/register") != nullptr);
  std::printf("[PASS] Group 5: AssetModule 3 routes registration linkage\n");
}

int main() {
  TestHashVerifyAndSecurity();
  TestDepsJsonValidation();
  TestManifestFilterEtagAndVersionBump();
  TestHttpStreamSlowClientAnd304();
  TestAssetModuleRoutes();
  std::printf("=== ALL 5 BATCH 3C ASSET MANIFEST TEST GROUPS PASSED ===\n");
  return 0;
}
