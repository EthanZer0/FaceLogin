#include "fl/matching.hpp"
#include <cmath>
#include <map>
namespace fl
{
std::vector<float> Normalize(std::span<const float> v)
{
    if (v.size() != 512)
        throw std::runtime_error("vision.dimension");
    double norm = 0;
    for (float x : v)
    {
        if (!std::isfinite(x))
            throw std::runtime_error("vision.invalidVector");
        norm += static_cast<double>(x) * x;
    }
    if (norm < 1e-12)
        throw std::runtime_error("vision.zeroVector");
    std::vector<float> r(v.begin(), v.end());
    for (auto &x : r)
        x = static_cast<float>(x / std::sqrt(norm));
    return r;
}
float Cosine(std::span<const float> a, std::span<const float> b)
{
    auto x = Normalize(a), y = Normalize(b);
    double s = 0;
    for (size_t k = 0; k < x.size(); k++)
        s += static_cast<double>(x[k]) * y[k];
    return static_cast<float>(std::clamp(s, -1.0, 1.0));
}
std::optional<Match> MatchFace(std::span<const float> probe, const std::vector<FaceTemplate> &faces,
                               const std::string &compat, float threshold, float margin,
                               const std::string &target)
{
    std::map<std::string, float> scores;
    for (auto &f : faces)
    {
        if (f.compatibility != compat)
            continue;
        float s = Cosine(probe, f.embedding);
        auto [it, inserted] = scores.try_emplace(f.sid, s);
        if (!inserted)
            it->second = std::max(it->second, s);
    }
    Match best;
    float runner = -1;
    best.score = -1;
    for (auto &[sid, s] : scores)
    {
        if (s > best.score)
        {
            runner = best.score;
            best = {sid, s};
        }
        else
            runner = std::max(runner, s);
    }
    if (best.sid.empty() || best.score < threshold || best.score - runner < margin ||
        (!target.empty() && best.sid != target))
        return {};
    return best;
}
} // namespace fl
