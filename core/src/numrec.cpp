#include "numrec.h"

#include <algorithm>
#include <cctype>
#include <numeric>

#include <opencv2/imgproc.hpp>

namespace sokuryo {

namespace {
const int BATCH = 64;
}

NumRecognizer::NumRecognizer(const std::string& model_path, bool use_gpu) {
    sess_ = make_session(model_path, use_gpu);
    Ort::AllocatorWithDefaultOptions alloc;
    inp_ = sess_->GetInputNameAllocated(0, alloc).get();
    out_ = sess_->GetOutputNameAllocated(0, alloc).get();
    auto meta = sess_->GetModelMetadata();
    chars_ = meta.LookupCustomMetadataMapAllocated("character", alloc).get();
    height_ = std::stoi(meta.LookupCustomMetadataMapAllocated("height", alloc).get());
    stride_ = std::stoi(meta.LookupCustomMetadataMapAllocated("stride", alloc).get());
}

void NumRecognizer::recognize(const cv::Mat& gray, std::vector<Token*>& tokens) {
    std::vector<int> order(tokens.size());
    std::iota(order.begin(), order.end(), 0);
    auto ratio = [&](int i) {
        const Token& t = *tokens[i];
        return static_cast<double>(t.x1 - t.x0) / std::max(1, t.y1 - t.y0);
    };
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return ratio(a) < ratio(b); });
    Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    for (size_t s = 0; s < order.size(); s += BATCH) {
        size_t n = std::min<size_t>(BATCH, order.size() - s);
        std::vector<cv::Mat> imgs(n);
        int maxw = 0;
        for (size_t k = 0; k < n; ++k) {
            const Token& t = *tokens[order[s + k]];
            cv::Mat crop = gray(cv::Rect(t.x0, t.y0, t.x1 - t.x0, t.y1 - t.y0));
            int nw = std::max(height_ / 2, iround(static_cast<double>(crop.cols) * height_ / crop.rows));
            cv::Mat rs;
            cv::resize(crop, rs, cv::Size(nw, height_), 0, 0, cv::INTER_AREA);
            cv::Mat f(height_, nw, CV_32FC1);
            // 学習時の前処理（tools/train_num.py の prep）と同じ: インクを1、地を0にする
            for (int yy = 0; yy < height_; ++yy) {
                const uchar* src = rs.ptr<uchar>(yy);
                float* dst = f.ptr<float>(yy);
                for (int xx = 0; xx < nw; ++xx) dst[xx] = (255.0f - src[xx]) / 255.0f;
            }
            imgs[k] = f;
            maxw = std::max(maxw, nw);
        }
        maxw = (maxw + stride_ - 1) / stride_ * stride_;
        std::vector<float> x(n * height_ * static_cast<size_t>(maxw), 0.0f);
        for (size_t k = 0; k < n; ++k)
            for (int yy = 0; yy < height_; ++yy)
                std::copy_n(imgs[k].ptr<float>(yy), imgs[k].cols, x.data() + (k * height_ + yy) * static_cast<size_t>(maxw));
        int64_t shape[4] = {static_cast<int64_t>(n), 1, height_, maxw};
        Ort::Value in = Ort::Value::CreateTensor<float>(mem, x.data(), x.size(), shape, 4);
        const char* in_names[] = {inp_.c_str()};
        const char* out_names[] = {out_.c_str()};
        auto outs = sess_->Run(Ort::RunOptions{nullptr}, in_names, &in, 1, out_names, 1);
        auto oshape = outs[0].GetTensorTypeAndShapeInfo().GetShape();
        int T = static_cast<int>(oshape[1]), C = static_cast<int>(oshape[2]);
        const float* logits = outs[0].GetTensorData<float>();
        std::vector<float> p(C);
        for (size_t k = 0; k < n; ++k) {
            Token& tok = *tokens[order[s + k]];
            int steps = std::max(1, imgs[k].cols / stride_);
            std::string chars;
            std::vector<double> confs;
            int prev = 0;
            for (int t = 0; t < std::min(steps, T); ++t) {
                const float* row = logits + (k * T + t) * static_cast<size_t>(C);
                float mx = *std::max_element(row, row + C), sum = 0.0f;
                for (int j = 0; j < C; ++j) { p[j] = std::exp(row[j] - mx); sum += p[j]; }
                for (int j = 0; j < C; ++j) p[j] /= sum;
                int j = static_cast<int>(std::max_element(p.begin(), p.end()) - p.begin());
                if (j != 0 && j != prev) {
                    chars.push_back(chars_[j - 1]);
                    confs.push_back(p[j]);
                } else if (j != 0 && !confs.empty()) {
                    confs.back() = std::max(confs.back(), static_cast<double>(p[j]));
                }
                prev = j;
            }
            tok.num = chars;
            tok.num_conf = confs.empty() ? 0.0 : round_n(*std::min_element(confs.begin(), confs.end()), 4);
        }
    }
}

bool looks_numeric(const std::string& ascii) {
    std::string t = remove_spaces(ascii);
    if (t.empty() || t.size() > 16) return false;
    size_t digits = 0;
    for (char c : t) if (c >= '0' && c <= '9') ++digits;
    return digits * 2 >= t.size();
}

}  // namespace sokuryo
