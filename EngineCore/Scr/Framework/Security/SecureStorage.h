#pragma once

// セーブデータのチート対策。
//
// ■ 方針: 「開発中は平文で編集」「プレイヤーのデータは暗号化」
//   - エディタ起動（LaunchSettings.json の startInGameMode=false）:
//       これまでどおり Data/CSV/*.csv を平文で読み書きする（CSVエディタで編集可能）。
//   - 実行モード起動（startInGameMode=true）または配布ビルド（PROJECT1_SHIPPING=1）:
//       保護対象のセーブ（WorldN_Clear.csv）は
//       Data/Save/Secure/*.sav に暗号化して保存し、平文CSVには一切書き込まない。
//       .sav が無いときの初期値は Data/CSV/リセットデータ/ から読む。
//
// ■ 保護の中身
//   1. AES-256-GCM で暗号化 + 改ざん検知（1byte でも変えると読めない）
//   2. ファイルパスを認証データに含める（World3 の .sav を World1 にコピーする等の差し替えを検知）
//   3. 鍵は「exe 内の秘密値」と「DPAPI で保護した PC/ユーザー固有の乱数」から導出
//      （他人のクリア済みセーブをコピーしても復号できない）
//   4. 書き込みごとに増える世代番号をレジストリにも保存（古いセーブへの巻き戻しを検知）
//   改ざん・巻き戻しを検知したファイルは *.bad に退避し、初期データで続行する。
//
// ■ 限界
//   オフラインゲームなので、exe を逆アセンブルして鍵を取り出す攻撃は完全には防げない。
//   メモ帳・バイナリエディタ・セーブ差し替え・巻き戻しといった一般的な改ざんを防ぐのが目的。

#include "Framework/Core/EngineCoreAPI.h"

#include <cstdint>
#include <string>

namespace Security
{
	enum class SecureReadResult
	{
		Ok,
		NotFound,
		Tampered,   // 復号失敗（改ざん・別PCからのコピー・鍵ファイル消失）
		RolledBack, // 古い世代のセーブに戻された
		IoError,
	};

	namespace SecureStorage
	{
		// 配布ビルド（EngineCore を PROJECT1_SHIPPING=1 でビルド）なら true。
		// true のとき: 常にプレイヤーモード / LaunchSettings 無視 / エディタ・デバッグキー無効。
		ENGINECORE_API bool IsShippingBuild() noexcept;

		// プレイヤーの PC（署名の秘密鍵が無い PC）または配布ビルドなら true。
		// true のとき: 常に実行モード・暗号化セーブ / LaunchSettings 無視 / エディタ・デバッグキー無効。
		ENGINECORE_API bool IsLockedDown() noexcept;

		// 起動直後（どの CSV も読む前）に 1 回だけ設定する。セッション中は切り替えない。
		// エディタ⇔実行モードのホットキー切替ではストレージは切り替わらない
		// （平文の開発データと暗号化セーブが混ざらないようにするため）。
		ENGINECORE_API void SetPlayerMode(bool playerMode) noexcept;
		ENGINECORE_API bool IsPlayerMode() noexcept;

		// 実行モード中のデバッグ操作（全クリア・無敵など）を許可するか。
		// 配布ビルドでは常に false。
		ENGINECORE_API void SetDebugCheatsAllowed(bool allowed) noexcept;
		ENGINECORE_API bool AreDebugCheatsAllowed() noexcept;

		// 保護対象のセーブか（Data/CSV/WorldN_Clear.csv）。
		ENGINECORE_API bool IsProtectedSavePath(const std::string& pathUtf8) noexcept;
		// 今のモードで、このパスを暗号化セーブとして扱うか。
		ENGINECORE_API bool ShouldUseSecureSave(const std::string& pathUtf8) noexcept;

		// 暗号化セーブの保存先（絶対パス, UTF-8）。
		ENGINECORE_API std::string GetSecureSavePath(const std::string& pathUtf8);
		// .sav が無いときの初期データ（リセットデータ優先）。
		ENGINECORE_API std::string GetDefaultDataPath(const std::string& pathUtf8);

		ENGINECORE_API SecureReadResult ReadSecure(const std::string& pathUtf8, std::string& outData) noexcept;
		ENGINECORE_API bool WriteSecure(const std::string& pathUtf8, const std::string& data) noexcept;
		// 暗号化セーブを全部消してニューゲームにする（世代番号は残すので巻き戻し検知は有効なまま）。
		ENGINECORE_API int DeleteAllSecureSaves() noexcept;

		// 起動後に検知した改ざんの回数（ゲーム側で警告表示などに使える）。
		ENGINECORE_API std::uint32_t GetTamperDetectionCount() noexcept;
		ENGINECORE_API void ReportTamper(const char* what) noexcept;

		ENGINECORE_API const char* ToString(SecureReadResult result) noexcept;
	}
}
