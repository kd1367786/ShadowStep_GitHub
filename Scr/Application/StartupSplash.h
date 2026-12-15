#pragma once

#include <Windows.h>
#include <atomic>
#include <thread>

// 起動中だけ出すスプラッシュ（ローディング）画面。
//
// メインウィンドウは初期化（D3D12・シェーダー・シーン読み込み）の間は応答できず、
// 表示すると白い画面や組み立て途中の空シーンが見えてしまうので非表示にしている。
// その間は別スレッドでゲームの一枚絵を表示し、準備ができたらゆっくり暗転してから本編へ渡す。
// 別スレッドでメッセージを処理するので、初期化中でも「応答なし」にならない。
//
// 演出: 黒からフェードイン → 一枚絵をゆっくり流しながら NOW LOADING
//       → FadeOutAndWait() でゆっくり暗転 → 真っ黒になった所でメインウィンドウへ切り替え。
class StartupSplash
{
public:
	// 一枚絵（プロジェクトルート相対）。差し替えたい時はこのファイルを置き換える。
	// 見つからない時はタイトル文字だけの黒い画面になる。
	static constexpr const wchar_t* kKeyArtPath = L"Asset/Texture/Splash/StartupKeyArt.jpg";

	StartupSplash() = default;
	~StartupSplash();

	StartupSplash(const StartupSplash&) = delete;
	StartupSplash& operator=(const StartupSplash&) = delete;

	// rect: スクリーン座標でのウィンドウ位置（メインウィンドウと同じ場所に出す）。
	void Show(HINSTANCE instance, const RECT& rect, const wchar_t* title);
	// 一枚絵を最低限見せた後、ゆっくり暗転させ、真っ黒になるまで待つ。
	// この後でメインウィンドウを表示し、Close() で閉じる。
	void FadeOutAndWait();
	// スプラッシュを閉じ、スレッドの終了を待つ（演出なしで即座に）。何度呼んでもよい。
	void Close();
	bool IsShown() const { return m_thread.joinable(); }

private:
	void ThreadMain(HINSTANCE instance, RECT rect, const wchar_t* title);

	std::thread m_thread;
	std::atomic<HWND> m_hWnd{ nullptr };
	std::atomic<bool> m_closeRequested{ false };
	std::atomic<bool> m_fadeOutRequested{ false };
	HANDLE m_fadeOutDoneEvent = nullptr;
};
