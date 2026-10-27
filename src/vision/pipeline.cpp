#include "fl/vision.hpp"
#include "fl/matching.hpp"
#include <opencv2/imgproc.hpp>
#include <cmath>
#include <numeric>
namespace fl
{
namespace
{
std::vector<Ort::Value> Run(Ort::Session &s, std::vector<float> &input, std::array<int64_t, 4> shape,
                          AnalysisTimings *timings = nullptr)
{
    Ort::AllocatorWithDefaultOptions allocator;
    auto inputName = s.GetInputNameAllocated(0, allocator);
    std::vector<std::string> names;
    std::vector<const char *> outputs;
    for (size_t k = 0; k < s.GetOutputCount(); k++)
        names.push_back(s.GetOutputNameAllocated(k, allocator).get());
    for (auto &name : names)
        outputs.push_back(name.c_str());
    const char *in[] = {inputName.get()};
    auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    auto tensor = Ort::Value::CreateTensor<float>(mem, input.data(), input.size(), shape.data(), 4);
    if (timings)
        timings->Mark("detectSetup");
    auto result = s.Run(Ort::RunOptions{}, in, &tensor, 1, outputs.data(), outputs.size());
    if (timings)
        timings->Mark("detectInference");
    return result;
}
std::vector<float> Tensor(const cv::Mat &bgr, float mean, float scale)
{
    std::vector<float> r(bgr.total() * 3);
    for (int y = 0; y < bgr.rows; y++)
        for (int x = 0; x < bgr.cols; x++)
        {
            auto pixel = bgr.at<cv::Vec3b>(y, x);
            for (int c = 0; c < 3; c++)
                r[static_cast<size_t>(c) * bgr.total() + y * bgr.cols + x] = (pixel[2 - c] - mean) * scale;
        }
    return r;
}
float IoU(const cv::Rect2f &a, const cv::Rect2f &b)
{
    float intersection = (a & b).area();
    return intersection / (a.area() + b.area() - intersection + 1e-8f);
}
} // namespace
cv::Mat Align(const cv::Mat &image, const std::array<cv::Point2f, 5> &p)
{
    const std::array<cv::Point2f, 5> target{{{38.2946f, 51.6963f},
                                             {73.5318f, 51.5014f},
                                             {56.0252f, 71.7366f},
                                             {41.5493f, 92.3655f},
                                             {70.7299f, 92.2041f}}};
    cv::Mat a(10, 4, CV_64F), b(10, 1, CV_64F);
    for (int k = 0; k < 5; k++)
    {
        if (!std::isfinite(p[k].x) || !std::isfinite(p[k].y))
            throw std::runtime_error("vision.landmarks");
        a.at<double>(2 * k, 0) = p[k].x;
        a.at<double>(2 * k, 1) = -p[k].y;
        a.at<double>(2 * k, 2) = 1;
        a.at<double>(2 * k, 3) = 0;
        a.at<double>(2 * k + 1, 0) = p[k].y;
        a.at<double>(2 * k + 1, 1) = p[k].x;
        a.at<double>(2 * k + 1, 2) = 0;
        a.at<double>(2 * k + 1, 3) = 1;
        b.at<double>(2 * k) = target[k].x;
        b.at<double>(2 * k + 1) = target[k].y;
    }
    cv::Mat x;
    if (!cv::solve(a, b, x, cv::DECOMP_SVD) || std::hypot(x.at<double>(0), x.at<double>(1)) < 1e-6)
        throw std::runtime_error("vision.alignment");
    cv::Mat transform = (cv::Mat_<double>(2, 3) << x.at<double>(0), -x.at<double>(1), x.at<double>(2),
                         x.at<double>(1), x.at<double>(0), x.at<double>(3)),
            out;
    cv::warpAffine(image, out, transform, {112, 112}, cv::INTER_LINEAR, cv::BORDER_CONSTANT);
    return out;
}
Pipeline::Pipeline(const std::filesystem::path &dir, int threads) : model_(ModelManifest::Load(dir))
{
    options_.SetIntraOpNumThreads(std::clamp(threads, 1, 2));
    options_.SetInterOpNumThreads(1);
    options_.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    options_.AddConfigEntry("session.intra_op.allow_spinning", "0");
    detector_ = std::make_unique<Ort::Session>(env_, (dir / model_.detector).c_str(), options_);
    recognizer_ = std::make_unique<Ort::Session>(env_, (dir / model_.recognizer).c_str(), options_);
    if (!model_.landmark.empty())
        landmark_ = std::make_unique<Ort::Session>(env_, (dir / model_.landmark).c_str(), options_);
    if (!model_.antispoof.empty())
        antispoof_ = std::make_unique<Ort::Session>(env_, (dir / model_.antispoof).c_str(), options_);
}
std::vector<Detection> Pipeline::Detect(const cv::Mat &image, AnalysisTimings &timings)
{
    constexpr int side = 640;
    float scale = std::min(static_cast<float>(side) / image.cols, static_cast<float>(side) / image.rows);
    cv::Mat resized, padded(side, side, CV_8UC3, cv::Scalar());
    cv::resize(image, resized,
               {std::max(1, static_cast<int>(image.cols * scale)),
                std::max(1, static_cast<int>(image.rows * scale))});
    resized.copyTo(padded(cv::Rect(0, 0, resized.cols, resized.rows)));
    auto input = Tensor(padded, 127.5f, 1 / 128.f);
    timings.Mark("detectPreprocess");
    auto out = Run(*detector_, input, {1, 3, side, side}, &timings);
    if (out.size() != 9)
        throw std::runtime_error("vision.detectorOutputs");
    std::vector<Detection> faces;
    for (size_t level = 0; level < 3; level++)
    {
        int stride = 8 << level;
        size_t anchors = static_cast<size_t>(side / stride) * (side / stride) * 2;
        auto scoreCount = out[level].GetTensorTypeAndShapeInfo().GetElementCount();
        if (scoreCount != anchors ||
            out[level + 3].GetTensorTypeAndShapeInfo().GetElementCount() != anchors * 4 ||
            out[level + 6].GetTensorTypeAndShapeInfo().GetElementCount() != anchors * 10)
            throw std::runtime_error("vision.detectorShape");
        const float *scores = out[level].GetTensorData<float>(),
                    *boxes = out[level + 3].GetTensorData<float>(),
                    *points = out[level + 6].GetTensorData<float>();
        for (size_t k = 0; k < anchors; k++)
        {
            if (!std::isfinite(scores[k]) || scores[k] < .5f)
                continue;
            float cx = static_cast<float>((k / 2) % (side / stride) * stride),
                  cy = static_cast<float>((k / 2) / (side / stride) * stride);
            float left = (cx - boxes[k * 4] * stride) / scale, top = (cy - boxes[k * 4 + 1] * stride) / scale,
                  right = (cx + boxes[k * 4 + 2] * stride) / scale,
                  bottom = (cy + boxes[k * 4 + 3] * stride) / scale;
            if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(right) ||
                !std::isfinite(bottom) || right <= left || bottom <= top)
                continue;
            Detection d;
            d.box = {left, top, right - left, bottom - top};
            d.score = scores[k];
            for (int p = 0; p < 5; p++)
                d.points[p] = {(cx + points[k * 10 + p * 2] * stride) / scale,
                               (cy + points[k * 10 + p * 2 + 1] * stride) / scale};
            faces.push_back(d);
        }
    }
    timings.Mark("detectDecode");
    std::sort(faces.begin(), faces.end(), [](auto &a, auto &b) { return a.score > b.score; });
    std::vector<Detection> kept;
    for (auto &f : faces)
    {
        bool overlap = false;
        for (auto &k : kept)
            if (IoU(f.box, k.box) > .4f)
            {
                overlap = true;
                break;
            }
        if (!overlap)
            kept.push_back(f);
    }
    timings.Mark("detectNms");
    return kept;
}
std::vector<float> Pipeline::Recognize(const cv::Mat &chip)
{
    auto input = Tensor(chip, 127.5f, 1 / 127.5f);
    auto out = Run(*recognizer_, input, {1, 3, 112, 112});
    if (out.size() != 1 || out[0].GetTensorTypeAndShapeInfo().GetElementCount() != 512)
        throw std::runtime_error("vision.recognizerShape");
    return Normalize({out[0].GetTensorData<float>(), 512});
}
bool Pipeline::Blink(const cv::Mat &image, const Detection &d)
{
    if (!landmark_)
        throw std::runtime_error("liveness.modelMissing");
    float side = std::max(d.box.width, d.box.height) * 1.5f;
    float scale = 192 / side;
    cv::Mat affine = (cv::Mat_<double>(2, 3) << scale, 0, 96 - (d.box.x + d.box.width / 2) * scale, 0, scale,
                      96 - (d.box.y + d.box.height / 2) * scale),
            chip;
    cv::warpAffine(image, chip, affine, {192, 192});
    auto input = Tensor(chip, 0, 1);
    auto out = Run(*landmark_, input, {1, 3, 192, 192});
    if (out[0].GetTensorTypeAndShapeInfo().GetElementCount() != 212)
        throw std::runtime_error("liveness.landmarkShape");
    auto p = out[0].GetTensorData<float>();
    auto point = [&](int k) { return cv::Point2f(p[k * 2], p[k * 2 + 1]); };
    auto ear = [&](int inner, int outer, std::array<int, 3> upper, std::array<int, 3> lower) {
        double vertical = 0;
        for (int k = 0; k < 3; k++)
            vertical += cv::norm(point(upper[k]) - point(lower[k]));
        return static_cast<float>(vertical / (6 * cv::norm(point(inner) - point(outer)) + 1e-8));
    };
    float value = (ear(35, 39, {41, 40, 42}, {36, 33, 37}) + ear(89, 93, {96, 94, 95}, {91, 87, 90})) / 2;
    if (!std::isfinite(value))
        return false;
    if (value < .09f)
        eyesClosed_ = true;
    if (eyesClosed_ && value > .13f)
        blinkSeen_ = true;
    return blinkSeen_;
}
bool Pipeline::AntiSpoof(const cv::Mat &image, const Detection &d)
{
    if (!antispoof_)
        throw std::runtime_error("liveness.modelMissing");
    auto &config = model_.document.at("antispoof");
    if (config.at("adapter") != "facenox-bgr128-logits-v1")
        throw std::runtime_error("liveness.adapter");
    float scale = config.at("cropScale").get<float>();
    if (!std::isfinite(scale) || scale < 1 || scale > 4)
        throw std::runtime_error("liveness.crop");
    int side = static_cast<int>(std::max(d.box.width, d.box.height) * scale);
    int x = static_cast<int>(d.box.x + d.box.width / 2 - side / 2),
        y = static_cast<int>(d.box.y + d.box.height / 2 - side / 2);
    cv::Rect requested(x, y, side, side), clipped = requested & cv::Rect(0, 0, image.cols, image.rows);
    if (clipped.empty())
        return false;
    cv::Mat padded, chip;
    cv::copyMakeBorder(image(clipped), padded, clipped.y - y, y + side - clipped.y - clipped.height,
                       clipped.x - x, x + side - clipped.x - clipped.width, cv::BORDER_REFLECT_101);
    cv::resize(padded, chip, {128, 128}, 0, 0, side < 128 ? cv::INTER_LANCZOS4 : cv::INTER_AREA);
    std::vector<float> input(3 * 128 * 128);
    for (int r = 0; r < 128; r++)
        for (int c = 0; c < 128; c++)
            for (int k = 0; k < 3; k++)
                input[k * 128 * 128 + r * 128 + c] = chip.at<cv::Vec3b>(r, c)[k] / 255.f;
    auto out = Run(*antispoof_, input, {1, 3, 128, 128});
    if (out.size() != 1 || out[0].GetTensorTypeAndShapeInfo().GetElementCount() != 2)
        throw std::runtime_error("liveness.output");
    auto scores = out[0].GetTensorData<float>();
    double difference = static_cast<double>(scores[0]) - scores[1];
    return std::isfinite(difference) && difference >= config.at("threshold").get<double>();
}
Json Pipeline::Analyze(const cv::Mat &image, const std::string &liveness, bool extractIdentity, bool measure)
{
    AnalysisTimings timings(measure, extractIdentity);
    if (image.empty() || image.type() != CV_8UC3)
    {
        Json result{{"status", "camera.warming"}};
        timings.Complete(result);
        return result;
    }
    auto faces = Detect(image, timings);
    Json display{{"width", image.cols}, {"height", image.rows}, {"boxes", Json::array()}};
    for (const auto &face : faces)
        display["boxes"].push_back({face.box.x, face.box.y, face.box.width, face.box.height});
    auto status = [&display, &timings](const char *key) {
        display["status"] = key;
        timings.Complete(display);
        return display;
    };
    if (faces.size() != 1)
    {
        eyesClosed_ = false;
        blinkSeen_ = false;
        livenessIdentity_.clear();
    }
    if (faces.empty())
        return status("vision.noFace");
    if (faces.size() != 1)
        return status("vision.multipleFaces");
    auto &d = faces[0];
    Json previewPoints = Json::array();
    for (const auto &p : d.points)
        previewPoints.push_back({p.x, p.y});
    display["landmarks"] = std::move(previewPoints);
    auto bounds = d.box & cv::Rect2f(0, 0, static_cast<float>(image.cols), static_cast<float>(image.rows));
    if (bounds.width < 80 || bounds.height < 80)
        return status("vision.tooSmall");
    timings.Mark("other");
    cv::Mat chip = Align(image, d.points), gray, laplace;
    timings.Mark("alignment");
    cv::cvtColor(chip, gray, cv::COLOR_BGR2GRAY);
    cv::Laplacian(gray, laplace, CV_64F);
    cv::Scalar mean, stddev;
    cv::meanStdDev(laplace, mean, stddev);
    double brightness = cv::mean(gray)[0];
    timings.Mark("quality");
    if (brightness < 25 || brightness > 235)
        return status("vision.lighting");
    if (stddev[0] * stddev[0] < 25)
        return status("vision.blurry");
    if (!extractIdentity)
        return status("enrollment.previewReady");
    bool live = true;
    auto embedding = Recognize(chip);
    timings.Mark("recognition");
    if (liveness == "blink")
    {
        if (livenessIdentity_.empty() || Cosine(embedding, livenessIdentity_) < model_.threshold)
        {
            eyesClosed_ = false;
            blinkSeen_ = false;
            livenessIdentity_ = embedding;
        }
        live = Blink(image, d);
    }
    else if (liveness == "antispoof")
        live = AntiSpoof(image, d);
    else if (liveness != "none")
        throw std::runtime_error("liveness.mode");
    if (liveness != "none")
        timings.Mark("liveness");
    Json points = Json::array();
    for (auto &p : d.points)
        points.push_back({p.x, p.y});
    display.update({{"status", live ? "vision.ready" : "liveness.waiting"},
                    {"landmarks", points},
                    {"embedding", embedding},
                    {"live", live},
                    {"compatibility", model_.compatibility}});
    timings.Complete(display);
    return display;
}
} // namespace fl
