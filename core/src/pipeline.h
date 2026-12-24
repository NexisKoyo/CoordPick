// PDF 1件の処理全体（試作 cli.py の run に対応）。コマンドライン版とDLLの両方から呼ぶ。
#pragma once
#include <functional>
#include <string>

#include "util.h"

namespace sokuryo {

struct RunOptions {
    std::string pdf;
    std::string pages;          // '32-150,153' の形。空なら全ページ
    std::string out;            // 出力先のフォルダ
    std::string cache;          // OCR結果の保存先（試作の work/ocr と同じ形式。相互に読める）
    std::string profiles;       // プロファイルのJSON
    std::string models;         // モデルのフォルダ
    std::string corrections;    // 人の修正（JSON）。空なら使わない
    bool use_gpu = true;        // GPUが使えなければ自動でCPUになる
    bool use_num = true;        // 専用認識器の読みを使う
    bool force_ocr = false;
    std::string num_model;      // 専用認識器のONNX。空なら models の lineprinter_num.onnx（学習し直した版に差し替えるとき指定する）
    std::string train_out;      // 空でなければ、値を確かめられたセルの画像と値を学習データとしてここに書く（設計書 6.3）
    std::function<void(const std::string&)> log;
    // 進み具合の通知。false を返すと中断する
    std::function<bool(int done, int total)> progress;
};

// 出力: points.csv / points_all.json / duplicates.json / blocks/pNNNN.json / report.txt
// 戻り値: 件数の集計
json run(const RunOptions& opt);

// 専用認識器のONNXで学習データのセルを読み、正解と一致した数を返す（学習し直したモデルを差し替える前の確認）。
// data: labels.jsonl と img/ のあるフォルダ（その下のフォルダも見る）。評価用（split=test）と全体の両方を数える
json eval_num(const std::string& model, const std::string& data, bool use_gpu);

}  // namespace sokuryo
