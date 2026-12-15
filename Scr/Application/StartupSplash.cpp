#include "Application/StartupSplash.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <wincodec.h>
#include <wrl/client.h>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "msimg32.lib")

namespace
{
	constexpr const wchar_t* kSplashClassName = L"Project1StartupSplash";
	constexpr UINT_PTR kFrameTimerId = 1;
	constexpr UINT     kCloseMessage = WM_APP + 1;

	// 演出の時間（秒）。
	constexpr double kFadeInSeconds  = 0.8;  // 黒 → 一枚絵
	constexpr double kMinHoldSeconds = 1.2;  // 起動が速くても、一枚絵はこれだけ見せる
	constexpr double kFadeOutSeconds = 1.4;  // 一枚絵 → 黒（ゆっくり暗転）
	constexpr double kPanSeconds     = 30.0; // 一枚絵をゆっくり横に流す時間
	constexpr double kArtOverscan    = 1.06; // 流すための余白（画面より少し大きく拡大しておく）

	double Clamp01(double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }
	double SmoothStep(double e0, double e1, double x)
	{
		const double t = Clamp01((x - e0) / (e1 - e0));
		return t * t * (3.0 - 2.0 * t);
	}
	COLORREF LerpColor(COLORREF a, COLORREF b, double t)
	{
		auto ch = [t](int x, int y) { return static_cast<BYTE>(x + (y - x) * t + 0.5); };
		return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)), ch(GetBValue(a), GetBValue(b)));
	}

	struct SplashRenderer
	{
		std::wstring title;
		int width = 1;
		int height = 1;

		// 一枚絵（画面より少し大きく拡大済み・周辺減光込み）。
		HDC     artDC = nullptr;
		HBITMAP artBitmap = nullptr;
		HGDIOBJ artOldBitmap = nullptr;
		int     artWidth = 0;
		int     artHeight = 0;

		// 暗転用の 1x1 の黒（AlphaBlend で全面に引き伸ばす）。
		HDC     blackDC = nullptr;
		HBITMAP blackBitmap = nullptr;
		HGDIOBJ blackOldBitmap = nullptr;

		HFONT loadingFont = nullptr;
		HFONT titleFont = nullptr;

		LARGE_INTEGER freq{};
		LARGE_INTEGER start{};
		double fadeOutStart = -1.0;
		bool   fadeOutDoneSignaled = false;

		std::atomic<bool>* fadeOutRequested = nullptr;
		HANDLE fadeOutDoneEvent = nullptr;

		double Now() const
		{
			LARGE_INTEGER now{};
			::QueryPerformanceCounter(&now);
			return static_cast<double>(now.QuadPart - start.QuadPart) / static_cast<double>(freq.QuadPart);
		}

		void ResetClock()
		{
			::QueryPerformanceFrequency(&freq);
			::QueryPerformanceCounter(&start);
		}

		void CreateResources(HDC refDC)
		{
			blackDC = ::CreateCompatibleDC(refDC);
			BITMAPINFO bi{};
			bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
			bi.bmiHeader.biWidth = 1;
			bi.bmiHeader.biHeight = 1;
			bi.bmiHeader.biPlanes = 1;
			bi.bmiHeader.biBitCount = 32;
			void* bits = nullptr;
			blackBitmap = ::CreateDIBSection(refDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
			if (bits) *static_cast<uint32_t*>(bits) = 0;
			blackOldBitmap = ::SelectObject(blackDC, blackBitmap);

			const int loadingSize = (std::max)(13, height / 52);
			loadingFont = ::CreateFontW(-loadingSize, 0, 0, 0, FW_LIGHT, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
				OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Yu Gothic UI");
			const int titleSize = (std::max)(24, height / 12);
			titleFont = ::CreateFontW(-titleSize, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
				OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Yu Gothic UI");
		}

		// WIC で一枚絵を読み、画面を覆う大きさ（少し余白付き）に高品質で縮小しておく。
		bool LoadKeyArt(HDC refDC, const wchar_t* path)
		{
			using Microsoft::WRL::ComPtr;
			ComPtr<IWICImagingFactory> factory;
			if (FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
				return false;
			ComPtr<IWICBitmapDecoder> decoder;
			if (FAILED(factory->CreateDecoderFromFilename(path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)))
				return false;
			ComPtr<IWICBitmapFrameDecode> frame;
			if (FAILED(decoder->GetFrame(0, &frame)))
				return false;
			UINT srcW = 0, srcH = 0;
			if (FAILED(frame->GetSize(&srcW, &srcH)) || srcW == 0 || srcH == 0)
				return false;

			const double scale = (std::max)(static_cast<double>(width) / srcW, static_cast<double>(height) / srcH) * kArtOverscan;
			const UINT dstW = (std::max)(static_cast<UINT>(width), static_cast<UINT>(std::ceil(srcW * scale)));
			const UINT dstH = (std::max)(static_cast<UINT>(height), static_cast<UINT>(std::ceil(srcH * scale)));

			ComPtr<IWICBitmapScaler> scaler;
			if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
				FAILED(scaler->Initialize(frame.Get(), dstW, dstH, WICBitmapInterpolationModeHighQualityCubic)))
				return false;
			ComPtr<IWICFormatConverter> converter;
			if (FAILED(factory->CreateFormatConverter(&converter)) ||
				FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
				return false;

			BITMAPINFO bi{};
			bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
			bi.bmiHeader.biWidth = static_cast<LONG>(dstW);
			bi.bmiHeader.biHeight = -static_cast<LONG>(dstH); // 上から下
			bi.bmiHeader.biPlanes = 1;
			bi.bmiHeader.biBitCount = 32;
			void* bits = nullptr;
			HBITMAP bmp = ::CreateDIBSection(refDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
			if (!bmp || !bits) { if (bmp) ::DeleteObject(bmp); return false; }

			const UINT stride = dstW * 4;
			if (FAILED(converter->CopyPixels(nullptr, stride, stride * dstH, static_cast<BYTE*>(bits))))
			{
				::DeleteObject(bmp);
				return false;
			}

			// 周辺減光と下側のグラデーションを焼き込む。中央の絵を引き立て、右下の NOW LOADING を読みやすくする。
			auto* px = static_cast<uint8_t*>(bits);
			for (UINT y = 0; y < dstH; ++y)
			{
				const double v = static_cast<double>(y) / dstH;
				const double bottom = 1.0 - 0.6 * SmoothStep(0.62, 1.0, v);
				uint8_t* row = px + static_cast<size_t>(y) * stride;
				for (UINT x = 0; x < dstW; ++x)
				{
					const double u = static_cast<double>(x) / dstW;
					const double dx = u - 0.5;
					const double dy = (v - 0.45) * 1.25;
					const double vignette = 1.0 - 0.5 * SmoothStep(0.10, 0.55, dx * dx + dy * dy);
					const double f = vignette * bottom;
					uint8_t* p = row + x * 4;
					p[0] = static_cast<uint8_t>(p[0] * f);
					p[1] = static_cast<uint8_t>(p[1] * f);
					p[2] = static_cast<uint8_t>(p[2] * f);
				}
			}

			artDC = ::CreateCompatibleDC(refDC);
			artBitmap = bmp;
			artOldBitmap = ::SelectObject(artDC, artBitmap);
			artWidth = static_cast<int>(dstW);
			artHeight = static_cast<int>(dstH);
			return true;
		}

		void Release()
		{
			if (artDC) { ::SelectObject(artDC, artOldBitmap); ::DeleteDC(artDC); artDC = nullptr; }
			if (artBitmap) { ::DeleteObject(artBitmap); artBitmap = nullptr; }
			if (blackDC) { ::SelectObject(blackDC, blackOldBitmap); ::DeleteDC(blackDC); blackDC = nullptr; }
			if (blackBitmap) { ::DeleteObject(blackBitmap); blackBitmap = nullptr; }
			if (loadingFont) { ::DeleteObject(loadingFont); loadingFont = nullptr; }
			if (titleFont) { ::DeleteObject(titleFont); titleFont = nullptr; }
		}

		void DrawLoadingIndicator(HDC dc, double t) const
		{
			const int margin = (std::max)(16, height * 6 / 100);
			const int lineThickness = (std::max)(1, height / 720);

			HGDIOBJ oldFont = ::SelectObject(dc, loadingFont);
			::SetBkMode(dc, TRANSPARENT);
			TEXTMETRICW tm{};
			::GetTextMetricsW(dc, &tm);
			const int spacing = (std::max)(2, static_cast<int>(tm.tmHeight * 0.32));
			::SetTextCharacterExtra(dc, spacing);

			const wchar_t* text = L"NOW LOADING";
			SIZE textSize{};
			::GetTextExtentPoint32W(dc, text, static_cast<int>(wcslen(text)), &textSize);
			const int textW = textSize.cx - spacing; // 最後の文字の後ろの余白は除く

			// ゆっくり明滅させる。
			const double breath = 0.5 + 0.5 * std::sin(t * 2.2);
			const COLORREF textColor = LerpColor(RGB(150, 142, 190), RGB(238, 232, 255), breath);

			const int textRight = width - margin;
			const int textLeft = textRight - textW;
			const int lineY = height - margin;
			const int textTop = lineY - lineThickness * 6 - textSize.cy;
			::SetTextColor(dc, textColor);
			::TextOutW(dc, textLeft, textTop, text, static_cast<int>(wcslen(text)));

			// 左側に、タイトル画面の UI と同じ菱形を3つ。順番に灯る。
			::SetTextCharacterExtra(dc, 0);
			const int diamondStep = (std::max)(8, static_cast<int>(tm.tmHeight * 0.75));
			const int activeDiamond = static_cast<int>(std::fmod(t * 2.5, 3.0));
			for (int i = 0; i < 3; ++i)
			{
				const COLORREF c = (i == activeDiamond) ? RGB(196, 160, 255) : RGB(92, 80, 130);
				::SetTextColor(dc, c);
				const int x = textLeft - spacing * 2 - (3 - i) * diamondStep;
				::TextOutW(dc, x, textTop, L"◆", 1);
			}
			::SelectObject(dc, oldFont);

			// 下に細い線。光がゆっくり左から右へ流れる。
			const int lineLeft = textLeft - spacing * 2 - 3 * diamondStep;
			const int lineW = textRight - lineLeft;
			RECT base{ lineLeft, lineY, textRight, lineY + lineThickness };
			HBRUSH baseBrush = ::CreateSolidBrush(RGB(70, 62, 104));
			::FillRect(dc, &base, baseBrush);
			::DeleteObject(baseBrush);

			const double sweep = std::fmod(t / 1.8, 1.0);
			const int glowW = (std::max)(8, lineW / 4);
			const int glowCenter = lineLeft + static_cast<int>((lineW + glowW) * sweep) - glowW / 2;
			const int segments = 12;
			for (int s = 0; s < segments; ++s)
			{
				// 中央が明るく、端に向かって線の色へ戻る。
				const double k = 1.0 - std::abs((s + 0.5) / segments * 2.0 - 1.0);
				const int x0 = glowCenter - glowW / 2 + glowW * s / segments;
				const int x1 = glowCenter - glowW / 2 + glowW * (s + 1) / segments;
				RECT r{ (std::max)(x0, lineLeft), lineY, (std::min)(x1, textRight), lineY + lineThickness };
				if (r.right <= r.left) continue;
				HBRUSH b = ::CreateSolidBrush(LerpColor(RGB(70, 62, 104), RGB(225, 212, 255), k));
				::FillRect(dc, &r, b);
				::DeleteObject(b);
			}
		}

		void Draw(HDC dc)
		{
			const double t = Now();

			// 一枚絵を描く（無ければタイトル文字だけ）。
			if (artDC)
			{
				const double pan = SmoothStep(0.0, 1.0, t / kPanSeconds);
				const int ox = static_cast<int>((artWidth - width) * (0.2 + 0.6 * pan));
				const int oy = (artHeight - height) / 2;
				::BitBlt(dc, 0, 0, width, height, artDC, ox, oy, SRCCOPY);
			}
			else
			{
				RECT all{ 0, 0, width, height };
				::FillRect(dc, &all, static_cast<HBRUSH>(::GetStockObject(BLACK_BRUSH)));
				HGDIOBJ oldFont = ::SelectObject(dc, titleFont);
				::SetBkMode(dc, TRANSPARENT);
				::SetTextColor(dc, RGB(214, 204, 240));
				::DrawTextW(dc, title.c_str(), -1, &all, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
				::SelectObject(dc, oldFont);
			}

			DrawLoadingIndicator(dc, t);

			// フェードイン / 暗転。
			if (fadeOutStart < 0.0 && fadeOutRequested && fadeOutRequested->load() && t >= kFadeInSeconds + kMinHoldSeconds)
				fadeOutStart = t;
			const double fadeIn = 1.0 - SmoothStep(0.0, kFadeInSeconds, t);
			const double fadeOut = fadeOutStart >= 0.0 ? SmoothStep(0.0, kFadeOutSeconds, t - fadeOutStart) : 0.0;
			const double black = (std::max)(fadeIn, fadeOut);
			if (black > 0.0)
			{
				BLENDFUNCTION blend{ AC_SRC_OVER, 0, static_cast<BYTE>(black * 255.0 + 0.5), 0 };
				::AlphaBlend(dc, 0, 0, width, height, blackDC, 0, 0, 1, 1, blend);
			}

			// 真っ黒を1フレーム描いてから、本編へ切り替えてよいと知らせる。
			if (fadeOutStart >= 0.0 && !fadeOutDoneSignaled && t - fadeOutStart >= kFadeOutSeconds + 0.03)
			{
				fadeOutDoneSignaled = true;
				if (fadeOutDoneEvent) ::SetEvent(fadeOutDoneEvent);
			}
		}

		void Paint(HWND hWnd)
		{
			PAINTSTRUCT ps{};
			HDC hdc = ::BeginPaint(hWnd, &ps);
			// ちらつかないよう、裏のビットマップに描いてから一度に転送する。
			HDC mem = ::CreateCompatibleDC(hdc);
			HBITMAP bmp = ::CreateCompatibleBitmap(hdc, width, height);
			HGDIOBJ old = ::SelectObject(mem, bmp);
			Draw(mem);
			::BitBlt(hdc, 0, 0, width, height, mem, 0, 0, SRCCOPY);
			::SelectObject(mem, old);
			::DeleteObject(bmp);
			::DeleteDC(mem);
			::EndPaint(hWnd, &ps);
		}
	};

	LRESULT CALLBACK SplashWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		auto* renderer = reinterpret_cast<SplashRenderer*>(::GetWindowLongPtrW(hWnd, GWLP_USERDATA));
		switch (msg)
		{
		case WM_NCCREATE:
		{
			const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
			::SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
			break;
		}
		case WM_ERASEBKGND:
			return 1;
		case WM_PAINT:
			if (renderer && renderer->blackDC)
			{
				renderer->Paint(hWnd);
				return 0;
			}
			else
			{
				// リソース作成前は黒で塗るだけ。
				PAINTSTRUCT ps{};
				HDC hdc = ::BeginPaint(hWnd, &ps);
				::FillRect(hdc, &ps.rcPaint, static_cast<HBRUSH>(::GetStockObject(BLACK_BRUSH)));
				::EndPaint(hWnd, &ps);
				return 0;
			}
		case WM_TIMER:
			if (wParam == kFrameTimerId)
			{
				::InvalidateRect(hWnd, nullptr, FALSE);
				return 0;
			}
			break;
		case WM_CLOSE:
			// ユーザーが閉じても、ここでは消さない（ゲーム本体の起動を続ける）。終了はアプリ側から行う。
			return 0;
		case WM_DESTROY:
			::KillTimer(hWnd, kFrameTimerId);
			::PostQuitMessage(0);
			return 0;
		default:
			break;
		}
		return ::DefWindowProcW(hWnd, msg, wParam, lParam);
	}
}

StartupSplash::~StartupSplash()
{
	Close();
}

void StartupSplash::Show(HINSTANCE instance, const RECT& rect, const wchar_t* title)
{
	if (m_thread.joinable()) return;
	m_closeRequested = false;
	m_fadeOutRequested = false;
	if (!m_fadeOutDoneEvent)
		m_fadeOutDoneEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
	else
		::ResetEvent(m_fadeOutDoneEvent);
	m_thread = std::thread(&StartupSplash::ThreadMain, this, instance, rect, title ? title : L"");
}

void StartupSplash::FadeOutAndWait()
{
	if (!m_thread.joinable() || !m_fadeOutDoneEvent) return;
	m_fadeOutRequested = true;
	// 演出の合計（最低表示 + 暗転）より十分長い上限。スプラッシュ側が止まっても起動は続ける。
	::WaitForSingleObject(m_fadeOutDoneEvent, 6000);
}

void StartupSplash::Close()
{
	if (m_thread.joinable())
	{
		m_closeRequested = true;
		if (HWND hWnd = m_hWnd.load())
		{
			// WM_CLOSE は無視するようにしているので、破棄はスレッド側で行わせる。
			::PostMessageW(hWnd, kCloseMessage, 0, 0);
		}
		m_thread.join();
		m_hWnd = nullptr;
	}
	if (m_fadeOutDoneEvent)
	{
		::CloseHandle(m_fadeOutDoneEvent);
		m_fadeOutDoneEvent = nullptr;
	}
}

void StartupSplash::ThreadMain(HINSTANCE instance, RECT rect, const wchar_t* title)
{
	const HRESULT comHr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

	SplashRenderer renderer;
	renderer.title = title;
	renderer.width = (std::max)(LONG(1), rect.right - rect.left);
	renderer.height = (std::max)(LONG(1), rect.bottom - rect.top);
	renderer.fadeOutRequested = &m_fadeOutRequested;
	renderer.fadeOutDoneEvent = m_fadeOutDoneEvent;
	renderer.ResetClock();

	WNDCLASSEXW wc{};
	wc.cbSize = sizeof(wc);
	wc.lpfnWndProc = SplashWndProc;
	wc.hInstance = instance;
	wc.hCursor = ::LoadCursor(nullptr, IDC_APPSTARTING);
	wc.hIcon = ::LoadIcon(nullptr, IDI_APPLICATION);
	wc.hbrBackground = static_cast<HBRUSH>(::GetStockObject(BLACK_BRUSH));
	wc.lpszClassName = kSplashClassName;
	HWND hWnd = nullptr;
	if (::RegisterClassExW(&wc) || ::GetLastError() == ERROR_CLASS_ALREADY_EXISTS)
	{
		hWnd = ::CreateWindowExW(
			WS_EX_APPWINDOW,
			kSplashClassName,
			title,
			WS_POPUP,
			rect.left,
			rect.top,
			renderer.width,
			renderer.height,
			nullptr,
			nullptr,
			instance,
			&renderer);
	}

	if (hWnd)
	{
		m_hWnd = hWnd;
		// 作成中に Close() が呼ばれていた場合（PostMessage が間に合わなかった）にも確実に閉じる。
		if (m_closeRequested)
		{
			::DestroyWindow(hWnd);
		}
		else
		{
			// まず黒い画面をすぐ出し、その後で一枚絵を読み込む（読み込み中も黒のまま）。
			::ShowWindow(hWnd, SW_SHOWNORMAL);
			::UpdateWindow(hWnd);
			::SetForegroundWindow(hWnd);

			HDC refDC = ::GetDC(hWnd);
			renderer.LoadKeyArt(refDC, kKeyArtPath);
			renderer.CreateResources(refDC);
			::ReleaseDC(hWnd, refDC);

			// フェードインは一枚絵の準備ができた時点から始める。
			renderer.ResetClock();
			::SetTimer(hWnd, kFrameTimerId, 15, nullptr);
			::InvalidateRect(hWnd, nullptr, FALSE);
		}

		MSG msg{};
		while (::GetMessageW(&msg, nullptr, 0, 0) > 0)
		{
			if (msg.message == kCloseMessage && msg.hwnd == hWnd)
			{
				::DestroyWindow(hWnd);
				continue;
			}
			::TranslateMessage(&msg);
			::DispatchMessageW(&msg);
		}
	}

	renderer.Release();
	// 何かで演出できなかった場合も、待っている側を止めない。
	if (m_fadeOutDoneEvent) ::SetEvent(m_fadeOutDoneEvent);
	if (SUCCEEDED(comHr)) ::CoUninitialize();
}
