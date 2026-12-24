/* sokuryo_core.dll の C API。C# の画面（WinForms）から P/Invoke で呼ぶ。
 * 文字列はすべて UTF-8。戻り値の文字列・バッファは sokuryo_free で解放する。
 */
#pragma once

#ifdef SOKURYO_EXPORTS
#define SOKURYO_API __declspec(dllexport)
#else
#define SOKURYO_API __declspec(dllimport)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* 進み具合の通知。0 を返すと処理を中断する */
typedef int (__stdcall *sokuryo_progress)(int done, int total, void* user);

SOKURYO_API const char* __stdcall sokuryo_version(void);

/* PDF 1件を処理する。
 * options_json: {"pdf":..., "pages":"32-150", "out":..., "cache":..., "profiles":..., "models":...,
 *                "use_gpu":true, "use_num":true, "force_ocr":false, "corrections":人の修正のJSON}
 * 戻り値: {"ok":true, "result":{件数の集計}} または {"ok":false, "error":"..."}
 * GPU が使えない環境では自動で CPU になる（result.gpu で分かる）。
 */
SOKURYO_API char* __stdcall sokuryo_run(const char* options_json, sokuryo_progress progress, void* user);

/* sokuryo_run の options_json には次も書ける（専用認識器の学習、設計書 6.4）:
 *   "num_model": 専用認識器のONNX（学習し直した版に差し替えるとき）
 *   "train_out": 値を確かめられたセルの画像と値を、学習データとしてこのフォルダに書く。result.train に件数が入る
 */

/* 専用認識器のONNXで学習データ（labels.jsonl と img/）のセルを読み、正解と一致した数を返す。
 * 戻り値: {"ok":true, "result":{"ok","total","test_ok","test_total","miss":[...]}}
 */
SOKURYO_API char* __stdcall sokuryo_eval_num(const char* model, const char* data, int use_gpu);

/* ページ数。開けなければ -1 */
SOKURYO_API int __stdcall sokuryo_page_count(const char* pdf);

/* ページをグレースケール（1画素1バイト、行は詰めて並ぶ）で描画する。index は0始まり。失敗したら NULL */
SOKURYO_API unsigned char* __stdcall sokuryo_render_page(const char* pdf, int index, int* width, int* height, double* dpi);

/* PDFを開いたままにして、ページを続けて描画する（画面のページ表示用）。開けなければ NULL */
SOKURYO_API void* __stdcall sokuryo_pdf_open(const char* pdf);
SOKURYO_API int __stdcall sokuryo_pdf_page_count(void* doc);
SOKURYO_API unsigned char* __stdcall sokuryo_pdf_render(void* doc, int index, int* width, int* height, double* dpi);
SOKURYO_API void __stdcall sokuryo_pdf_close(void* doc);

SOKURYO_API void __stdcall sokuryo_free(void* p);

#ifdef __cplusplus
}
#endif
