#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
class Database;class HttpServer;struct ModelAssetRecord;
namespace asset{
constexpr uint64_t kMaxAssetBytes=16777216ULL;
constexpr size_t kMaxManifestItems=128U,kMaxAssetDeps=32U;
std::string AssetDir();
std::string AssetCdnBase();
bool IsHex64Lower(std::string_view) noexcept;
bool IsAllowedFormat(std::string_view) noexcept;
const char* ContentTypeOf(std::string_view) noexcept;
std::string BlobFilePath(std::string_view,std::string_view,std::string_view);
bool VerifyFileSha256(const std::string&,std::string_view,uint64_t&);
bool ValidateDepsJson(std::string_view,std::string_view,std::string_view,std::string&);
void BuildManifestJson(const std::vector<ModelAssetRecord>&,std::string_view,std::string_view,std::string&,std::string&);
bool EtagMatches(std::string_view,std::string_view) noexcept;
}
void RegisterAssetModule(HttpServer&,Database&);
