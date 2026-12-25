// 汎用OCR（PP-OCR系のONNXモデル）と、罫線・手書き線の除去（試作 ocr.py に対応）。
#pragma once
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <onnxruntime_cxx_api.h>
#include <opencv2/core.hpp>

#include "util.h"

namespace sokuryo {

struct Token {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    std::string text;       // 文字種を制限しない読み
    double conf = 0.0;
    std::string ascii;      // 英数字と記号だけに制限した読み
    std::vector<std::vector<std::pair<std::string, double>>> cands;   // ascii の各文字の上位候補
    double det = 0.0;
    std::string num;        // 数値列の専用認識器の読み（かけた領域だけ）
    double num_conf = 0.0;
    bool form = false;      // 帳票にあらかじめ刷られた淡い文字（見出しなど）。データの行には使わない
    bool hw = false;        // 手書きの記入枠から読んだ値、またはその見出しとして置いたもの（hw.h）

    json to_json() const;
    static Token from_json(const json& d);
};

struct Box { int x0, y0, x1, y1; double score = 0.0; };

// 罫線で囲まれた枠。表（横罫線が狭い間隔で並び、縦罫線もある）かどうかを table に持つ
struct Frame {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    std::vector<int> hy, vx;    // 枠をほぼ貫く横罫線のY、縦罫線のX
    std::vector<int> sep;       // 帳票のページで、列の区切りとみなす縦罫線のX（桁ごとの細い線は含めない）
    bool table = false;

    json to_json() const;
    static Frame from_json(const json& d);
};

// 淡い色で刷られた帳票に、濃い字で印字したページかどうか（緑罫線の計算帳票など）
bool is_form_page(const cv::Mat& gray);
// 濃い印字だけの画像（data）と、帳票の刷りだけの画像（form。濃淡を強めてある）に分ける
void split_layers(const cv::Mat& gray, cv::Mat& data, cv::Mat& form);
// 文字を読むときの画像。帳票のページでは濃い印字だけの画像、それ以外は元の画像
cv::Mat work_image(const cv::Mat& gray);
// 罫線の枠を見つける。gray は元の画像
std::vector<Frame> find_frames(const cv::Mat& gray, double dpi);

// 推論セッションを作る。GPUが使えなければCPUで動く。used_gpu に実際に使った方を返す。
// GPUを試して使えなかったときは、gpu_error にその理由（利用者向けの説明と、ライブラリのメッセージ）を返す
std::unique_ptr<Ort::Session> make_session(const std::string& path, bool use_gpu, bool* used_gpu = nullptr,
                                           std::string* gpu_error = nullptr);
Ort::Env& ort_env();

class Detector {
public:
    Detector(const std::string& model_path, bool use_gpu);
    // 文字列領域の外接矩形を元画像の座標で返す
    std::vector<Box> detect(const cv::Mat& gray, double scale);
    bool gpu = false;
    std::string gpu_error;  // GPUを使えなかった理由（使えたとき、使わない指定のときは空）

private:
    std::unique_ptr<Ort::Session> sess_;
    std::string inp_, out_;
};

class Recognizer {
public:
    Recognizer(const std::string& model_path, bool use_gpu);
    // tokens の text / conf / ascii / cands を埋める
    void recognize(const cv::Mat& gray, std::vector<Token*>& tokens);

private:
    void decode(const float* p, int steps, int classes, Token& tok) const;
    std::unique_ptr<Ort::Session> sess_;
    std::string inp_, out_;
    std::vector<std::string> chars_;
    std::vector<int> ascii_idx_;
    std::vector<std::string> ascii_chars_;
};

// 罫線と手書きの縦線を消す。clean: 消去後の画像、ink: 黒画素マスク（0/1）、vert: 縦罫線マスク
void clean_page(const cv::Mat& gray, double dpi, cv::Mat& clean, cv::Mat& ink, cv::Mat& vert, int ink_below = 128);
void find_rules(const cv::Mat& ink, double dpi, cv::Mat& vert, cv::Mat& horiz);
cv::Mat find_slanted_strokes(const cv::Mat& ink, double dpi);
std::vector<Box> split_box(const cv::Mat& ink, const Box& box, const cv::Mat* vert, double split_gap = 1.8);
std::vector<Box> split_tall(const cv::Mat& ink, const Box& box, double gh_ref);

class OcrEngine {
public:
    OcrEngine(const std::string& det_path, const std::string& rec_path, bool use_gpu);
    // clean_out を渡すと、線を消した画像を返す（専用認識器が同じ画像を使うため）
    std::vector<Token> run(const cv::Mat& gray, double dpi, cv::Mat* clean_out = nullptr);
    bool gpu() const { return det_.gpu; }
    const std::string& gpu_error() const { return det_.gpu_error; }
    // 範囲の決まっている領域を読む（文字列の検出はしない）
    void recognize(const cv::Mat& gray, std::vector<Token*>& tokens) { rec_.recognize(gray, tokens); }

private:
    std::vector<Token> run_one(const cv::Mat& gray, double dpi, int ink_below, cv::Mat* clean_out,
                               const cv::Mat* extra_vert = nullptr, double split_gap = 1.8);
    Detector det_;
    Recognizer rec_;
};

}  // namespace sokuryo
