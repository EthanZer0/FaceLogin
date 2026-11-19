#pragma once
#include "identity.hpp"
#include "matching.hpp"
#include <sqlite3.h>
namespace fl
{
std::vector<BYTE> ProtectBytes(std::span<const BYTE>);
std::vector<BYTE> UnprotectBytes(std::span<const BYTE>);
struct FaceRows
{
    std::vector<FaceTemplate> usable;
    // Metadata only. Keep the original row available for deletion or recovery.
    std::vector<FaceTemplate> damaged;
    bool CanMatch(const std::string &compatibility, const std::string &owner) const;
};
class Store
{
    sqlite3 *db_ = nullptr;

  public:
    explicit Store(const std::filesystem::path &);
    ~Store();
    Store(const Store &) = delete;
    void Enroll(const Identity &, const Secret &, bool passwordless, const FaceTemplate &);
    void UpdatePassword(const Identity &, const Secret &, bool passwordless);
    std::vector<FaceTemplate> Faces();
    FaceRows ReadFaceRows(const std::string *sid = nullptr);
    Identity Account(const std::string &sid);
    Secret Password(const std::string &sid);
    void DeleteFace(const std::string &sid, int64_t id);
    void RenameFace(const std::string &sid, int64_t id, const std::string &label);
    Json Settings();
    void Settings(const Json &);
};
} // namespace fl
