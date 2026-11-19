#include "fl/model.hpp"
#include <bcrypt.h>
#include <sstream>
#include <iomanip>
namespace fl
{
std::filesystem::path ModelDirectory(const std::string &id, const std::filesystem::path &importedRoot,
                                     const std::filesystem::path &bundledRoot)
{
    if (id != "buffalo_l" && id != "antelopev2")
        throw std::runtime_error("model.unsupported");
    auto imported = importedRoot / id;
    // A corrupt user-imported pack must report its error rather than silently changing weights.
    return std::filesystem::exists(imported) ? imported : bundledRoot / id;
}
std::filesystem::path ModelDirectory(const std::string &id)
{
    return ModelDirectory(id, ModelDataDir(), ExeDir() / "bundled-models");
}
ModelManifest LoadModelForSelection(const std::string &id, const std::filesystem::path &directory)
{
    std::error_code error;
    const auto present = std::filesystem::exists(directory, error);
    if (!present && !error)
        throw std::runtime_error("model.notInstalled");
    try
    {
        auto manifest = ModelManifest::Load(directory);
        if (manifest.id == id)
            return manifest;
    }
    catch (const std::exception &)
    {
    }
    throw std::runtime_error("model.needsRepair");
}

Json VerifyBundledModels(const std::filesystem::path &root)
{
    Json models = Json::array();
    for (auto id : {"buffalo_l", "antelopev2"})
    {
        auto manifest = ModelManifest::Load(root / id);
        if (manifest.id != id || manifest.landmark.empty() || manifest.liveness.empty() ||
            manifest.document.at("files").size() != 4)
            throw std::runtime_error("model.incomplete");
        models.push_back({{"id", id}, {"compatibility", manifest.compatibility}});
    }
    return {{"default", "buffalo_l"}, {"models", models}};
}
std::string Sha256(const std::filesystem::path &p)
{
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::ifstream f(p, std::ios::binary);
    if (!f)
        throw std::runtime_error("model.missing");
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        throw std::runtime_error("hash.provider");
    if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) < 0)
    {
        BCryptCloseAlgorithmProvider(alg, 0);
        throw std::runtime_error("hash.create");
    }
    std::vector<char> b(65536);
    while (f)
    {
        f.read(b.data(), b.size());
        if (BCryptHashData(hash, reinterpret_cast<PUCHAR>(b.data()), static_cast<ULONG>(f.gcount()), 0) < 0)
        {
            BCryptDestroyHash(hash);
            BCryptCloseAlgorithmProvider(alg, 0);
            throw std::runtime_error("hash.update");
        }
    }
    BYTE digest[32];
    NTSTATUS status = BCryptFinishHash(hash, digest, 32, 0);
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (status < 0)
        throw std::runtime_error("hash.finish");
    std::ostringstream s;
    for (auto v : digest)
        s << std::hex << std::setfill('0') << std::setw(2) << static_cast<int>(v);
    return s.str();
}
ModelManifest ModelManifest::Load(const std::filesystem::path &dir)
{
    ModelManifest m;
    m.document = ReadJson(dir / "manifest.json");
    auto &j = m.document;
    if (j.at("schema") != 1 || j.at("embeddingDimension") != 512 ||
        j.at("preprocessing") != "arcface-rgb-127.5-v1" || j.at("alignment") != "arcface-five-point-v1")
        throw std::runtime_error("model.schema");
    m.id = j.at("id");
    if (m.id != "buffalo_l" && m.id != "antelopev2")
        throw std::runtime_error("model.unsupported");
    if (j.at("source").get<std::string>().empty() || j.at("license").get<std::string>().empty())
        throw std::runtime_error("model.provenance");
    m.threshold = j.at("threshold");
    m.margin = j.at("margin");
    if (!std::isfinite(m.threshold) || m.threshold <= 0 || m.threshold >= 1 || !std::isfinite(m.margin) ||
        m.margin <= 0 || m.margin >= 1)
        throw std::runtime_error("model.threshold");
    for (auto &[role, item] : j.at("files").items())
    {
        std::string file = item.at("name"), sha = item.at("sha256");
        if (file.empty() || file.find_first_of("/\\:") != std::string::npos || file == "." || file == ".." ||
            sha.size() != 64)
            throw std::runtime_error("model.path");
        if (Sha256(dir / file) != sha)
            throw std::runtime_error("model.hash");
        if (role == "detector")
            m.detector = file;
        else if (role == "recognizer")
            m.recognizer = file;
        else if (role == "landmark")
            m.landmark = file;
        else if (role == "liveness")
            m.liveness = file;
        else if (role == "antispoof")
            m.antispoof = file;
    }
    if (m.recognizer.empty() || m.detector.empty())
        throw std::runtime_error("model.incomplete");
    if (m.liveness.empty())
    {
        if (j.contains("liveness"))
            throw std::runtime_error("model.incomplete");
    }
    else
    {
        if (!j.contains("liveness"))
            throw std::runtime_error("liveness.adapter");
        auto &a = j.at("liveness");
        if (a.at("adapter") != "insightface-80-rgb-prob-v1")
            throw std::runtime_error("liveness.adapter");
        float threshold = a.at("threshold").get<float>();
        if (!std::isfinite(threshold) || threshold < 0 || threshold > 1)
            throw std::runtime_error("liveness.threshold");
    }
    if (m.antispoof.empty())
    {
        // A manifest that declares the optional section but no file is corrupt.
        if (j.contains("antispoof"))
            throw std::runtime_error("model.incomplete");
    }
    else
    {
        if (!j.contains("antispoof"))
            throw std::runtime_error("liveness.adapter");
        auto &a = j.at("antispoof");
        if (a.at("adapter") != "facenox-bgr128-logits-v1")
            throw std::runtime_error("liveness.adapter");
        float scale = a.at("cropScale").get<float>();
        float threshold = a.at("threshold").get<float>();
        if (!std::isfinite(scale) || scale < 1 || scale > 4)
            throw std::runtime_error("liveness.crop");
        if (!std::isfinite(threshold) || threshold < 0 || threshold > 20)
            throw std::runtime_error("liveness.threshold");
    }
    m.compatibility = m.id + ":" + j.at("files").at("recognizer").at("sha256").get<std::string>() +
                      ":arcface-rgb-127.5-v1:arcface-five-point-v1";
    return m;
}
} // namespace fl
