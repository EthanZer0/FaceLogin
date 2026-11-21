#include "fl/provider_art.hpp"
#include <array>
#include <span>
#include <utility>

namespace fl::provider
{
namespace
{
constexpr COLORREF Outline = RGB(24, 42, 34);
constexpr COLORREF Mint = RGB(198, 226, 211);
constexpr COLORREF Scan = RGB(141, 229, 188);
constexpr COLORREF Amber = RGB(255, 201, 128);
constexpr COLORREF Green = RGB(147, 237, 187);
constexpr COLORREF Red = RGB(255, 171, 161);

struct Point
{
    float x, y;
    constexpr Point operator+(Point b) const { return {x + b.x, y + b.y}; }
    constexpr Point operator*(float s) const { return {x * s, y * s}; }
};
struct Path
{
    std::array<Point, 96> vertices{};
    size_t length = 0;

    constexpr void Line(Point p) { vertices[length++] = p; }
    constexpr void Quad(Point control, Point end)
    {
        const Point start = vertices[length - 1];
        for (int i = 1; i <= 4; ++i)
        {
            const float t = i / 4.0f, u = 1.0f - t;
            Line(start * (u * u) + control * (2 * u * t) + end * (t * t));
        }
    }
    constexpr void Cubic(Point a, Point b, Point end)
    {
        const Point start = vertices[length - 1];
        for (int i = 1; i <= 8; ++i)
        {
            const float t = i / 8.0f, u = 1.0f - t;
            Line(start * (u * u * u) + a * (3 * u * u * t) + b * (3 * u * t * t) + end * (t * t * t));
        }
    }
    constexpr std::span<const Point> Points() const { return {vertices.data(), length}; }
};

constexpr auto Portrait = [] {
    Path path;
    path.Line({80, 50});
    path.Cubic({69, 50}, {61, 58}, {61, 69});
    path.Cubic({61, 78}, {65, 84}, {71, 88});
    path.Quad({73, 91}, {69, 93});
    path.Line({63, 96});
    path.Quad({51, 102}, {51, 110});
    path.Quad({51, 112}, {54, 112});
    for (size_t i = path.length; i > 0; --i)
    {
        const auto point = path.vertices[i - 1];
        path.Line({160 - point.x, point.y});
    }
    return path;
}();
constexpr auto RetryArc = [] {
    Path path;
    path.Line({101, 70});
    path.Cubic({97, 61}, {89, 56}, {80, 56});
    path.Cubic({66, 56}, {56, 67}, {56, 80});
    path.Cubic({56, 93}, {67, 104}, {80, 104});
    path.Cubic({91, 104}, {100, 98}, {103, 89});
    return path;
}();
constexpr std::array Check{Point{60, 80}, Point{74, 94}, Point{102, 66}};
constexpr std::array RetryTip{Point{88, 70}, Point{101, 70}, Point{101, 57}};

struct Raster
{
    uint32_t *pixels;
    int width, height;
    RECT mark;
    float scale;

    Point Map(Point p) const { return {mark.left + p.x * scale, mark.top + p.y * scale}; }
    void Blend(int x, int y, COLORREF color, float opacity) const
    {
        const unsigned a = unsigned(opacity * 255.0f + 0.5f);
        if (!a)
            return;
        auto &pixel = pixels[size_t(y) * width + x];
        auto channel = [a](unsigned source, unsigned destination) {
            return (source * a + destination * (255 - a) + 127) / 255;
        };
        pixel = (channel(255, pixel >> 24) << 24) |
                (channel(GetRValue(color), BYTE(pixel >> 16)) << 16) |
                (channel(GetGValue(color), BYTE(pixel >> 8)) << 8) |
                channel(GetBValue(color), BYTE(pixel));
    }
    void Stroke(Point start, Point end, float radius, COLORREF color, float opacity) const
    {
        const float dx = end.x - start.x, dy = end.y - start.y;
        const float lengthSquared = dx * dx + dy * dy;
        if (lengthSquared <= 0)
            return;
        const float fringe = radius + 0.5f, limit = fringe * fringe;
        const int left = std::max(0, int(std::floor(std::min(start.x, end.x) - fringe)));
        const int right = std::min(width, int(std::ceil(std::max(start.x, end.x) + fringe)));
        const int top = std::max(0, int(std::floor(std::min(start.y, end.y) - fringe)));
        const int bottom = std::min(height, int(std::ceil(std::max(start.y, end.y) + fringe)));
        for (int y = top; y < bottom; ++y)
            for (int x = left; x < right; ++x)
            {
                const float px = x + 0.5f - start.x, py = y + 0.5f - start.y;
                const float along = std::clamp((px * dx + py * dy) / lengthSquared, 0.0f, 1.0f);
                const float sx = px - along * dx, sy = py - along * dy;
                const float distance = sx * sx + sy * sy;
                if (distance < limit)
                    Blend(x, y, color, std::min(1.0f, fringe - std::sqrt(distance)) * opacity);
            }
    }
    void Line(std::span<const Point> points, float stroke, COLORREF color, float opacity = 1.0f) const
    {
        for (size_t i = 1; i < points.size(); ++i)
            Stroke(Map(points[i - 1]), Map(points[i]), stroke * scale / 2.0f, color, opacity);
    }
    void Ink(std::span<const Point> points, float stroke, COLORREF color) const
    {
        Line(points, stroke + 2.4f, Outline);
        Line(points, stroke, color);
    }
    std::pair<float, float> HorizontalSpan(std::span<const Point> points, float row) const
    {
        float left = float(width), right = 0;
        for (size_t i = 1; i < points.size(); ++i)
        {
            const auto a = points[i - 1], b = points[i];
            if (row < std::min(a.y, b.y) || row >= std::max(a.y, b.y))
                continue;
            const float x = a.x + (row - a.y) * (b.x - a.x) / (b.y - a.y);
            left = std::min(left, x);
            right = std::max(right, x);
        }
        return {left, right};
    }
    void FillPortrait(COLORREF color) const
    {
        // Every horizontal slice of the symmetric portrait is one filled span.
        std::array<Point, Portrait.length> points;
        std::transform(Portrait.Points().begin(), Portrait.Points().end(), points.begin(),
                       [&](Point p) { return Map(p); });
        const int top = std::max(0, int(std::floor(Map({0, 50}).y)));
        const int bottom = std::min(height, int(std::ceil(Map({0, 112}).y)));
        for (int y = top; y < bottom; ++y)
        {
            std::array<float, 4> left, right;
            for (size_t sample = 0; sample < left.size(); ++sample)
            {
                const float row = y + (sample + 0.5f) / left.size();
                const auto bounds = HorizontalSpan(points, row);
                left[sample] = bounds.first;
                right[sample] = bounds.second;
            }
            const int minX = std::max(0, int(std::floor(*std::min_element(left.begin(), left.end()))));
            const int maxX = std::min(width, int(std::ceil(*std::max_element(right.begin(), right.end()))));
            for (int x = minX; x < maxX; ++x)
            {
                float coverage = 0;
                for (size_t sample = 0; sample < left.size(); ++sample)
                    coverage += std::max(0.0f, std::min(x + 1.0f, right[sample]) - std::max(float(x), left[sample]));
                Blend(x, y, color, coverage / left.size());
            }
        }
    }
    void FillPupil(std::span<const Point> eyelids) const
    {
        Path opening;
        for (const auto point : eyelids)
            opening.Line(Map(point));
        const auto center = Map({80, 79});
        const float fillEdge = 8.5f * scale + 0.5f;
        const float outlineEdge = 9.6f * scale + 0.5f;
        const int top = std::max(0, int(std::floor(center.y - outlineEdge)));
        const int bottom = std::min(height, int(std::ceil(center.y + outlineEdge)));
        for (int y = top; y < bottom; ++y)
        {
            const float row = y + 0.5f;
            const auto [left, right] = HorizontalSpan(opening.Points(), row);
            const int start = std::max(0, int(std::floor(std::max(left, center.x - outlineEdge))));
            const int end = std::min(width, int(std::ceil(std::min(right, center.x + outlineEdge))));
            for (int x = start; x < end; ++x)
            {
                const float clip = std::max(0.0f, std::min(x + 1.0f, right) - std::max(float(x), left));
                const float dx = x + 0.5f - center.x, dy = row - center.y;
                const float distance = std::sqrt(dx * dx + dy * dy);
                Blend(x, y, Outline, clip * std::clamp(outlineEdge - distance, 0.0f, 1.0f));
                Blend(x, y, Amber, clip * std::clamp(fillEdge - distance, 0.0f, 1.0f));
            }
        }
    }
};

Path Corner(float extent, float x, float y)
{
    auto p = [&](float u, float v) { return Point{80 + x * u, 80 + y * v}; };
    Path path;
    path.Line(p(extent - 15, extent));
    path.Line(p(extent - 7, extent));
    path.Quad(p(extent, extent), p(extent, extent - 7));
    path.Line(p(extent, extent - 15));
    return path;
}
void DrawCorners(const Raster &raster, float extent, float opacity, COLORREF color)
{
    for (float x : {-1.0f, 1.0f})
        for (float y : {-1.0f, 1.0f})
        {
            const auto path = Corner(extent, x, y);
            raster.Line(path.Points(), 6.4f, Outline, opacity);
            raster.Line(path.Points(), 4.0f, color, opacity);
        }
}
void DrawEye(const Raster &raster, float closure)
{
    const float upper = 56.0f + 30.0f * closure;
    Path eyelids;
    eyelids.Line({45, 80});
    eyelids.Cubic({63, upper}, {97, upper}, {115, 80});
    if (closure < 1.0f)
    {
        const float lower = 101.0f - 15.0f * closure;
        eyelids.Cubic({97, lower}, {63, lower}, {45, 80});
        raster.FillPupil(eyelids.Points());
    }
    raster.Ink(eyelids.Points(), 5.6f, Amber);
}
} // namespace

void DrawStatusPortrait(uint32_t *pixels, int width, int height, RECT mark, StatusIcon icon)
{
    if (icon != StatusIcon::Waiting && icon != StatusIcon::Scan)
        return;
    const Raster raster{pixels, width, height, mark, (mark.right - mark.left) / 160.0f};
    raster.Line(Portrait.Points(), 2.4f, Outline);
    raster.FillPortrait(icon == StatusIcon::Scan ? Scan : Mint);
}
void DrawStatusFrame(uint32_t *pixels, int width, int height, RECT mark, StatusIcon icon, const StatusFrame &frame)
{
    const Raster raster{pixels, width, height, mark, (mark.right - mark.left) / 160.0f};
    if (icon == StatusIcon::Retry)
    {
        constexpr float Pi = 3.14159265358979323846f;
        const float angle = frame.retryAngle * Pi / 180.0f;
        const float cosAngle = std::cos(angle), sinAngle = std::sin(angle);
        auto rotate = [&](std::span<const Point> points) {
            Path result;
            for (const auto point : points)
            {
                const float x = point.x - 80, y = point.y - 80;
                result.Line({80 + x * cosAngle - y * sinAngle, 80 + x * sinAngle + y * cosAngle});
            }
            return result;
        };
        const auto arc = rotate(RetryArc.Points()), tip = rotate(RetryTip);
        for (auto points : {arc.Points(), tip.Points()})
            raster.Line(points, 7.4f, Outline, frame.retryAlpha);
        for (auto points : {arc.Points(), tip.Points()})
            raster.Line(points, 5.0f, Red, frame.retryAlpha);
        return;
    }
    const COLORREF color = icon == StatusIcon::Verified ? Green : icon == StatusIcon::Scan ? Scan : Mint;
    if (frame.cornersAlpha > 0)
        DrawCorners(raster, frame.extent, frame.cornersAlpha, color);
    if (icon == StatusIcon::Scan)
    {
        const std::array line{Point{48, frame.scanY}, Point{112, frame.scanY}};
        raster.Ink(line, 2.4f, RGB(241, 250, 245));
    }
    else if (icon == StatusIcon::Verified)
        raster.Ink(Check, 6.6f, Green);
    else if (icon == StatusIcon::Blink)
        DrawEye(raster, frame.blinkClosure);
}
} // namespace fl::provider
