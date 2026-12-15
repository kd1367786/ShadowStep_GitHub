#pragma once

// ゲームの中身（Data/ の JSON・CSV など）の改ざん検知。電子署名（ECDSA P-256）を使う。
//
// ■ 制作者の PC と、プレイヤーの PC の見分け方
//   制作者の PC には「署名の秘密鍵」がある（%USERPROFILE%\.Project1Dev\content_signing.key）。
//   ゲームには対になる「公開鍵」だけが埋め込まれている（ContentSigningPublicKey.inl）。
//   秘密鍵があり、それが公開鍵と対になっていれば制作者の PC と判断する。
//   公開鍵からは秘密鍵を作れないので、プレイヤーが鍵ファイルを偽造することはできない。
//
// ■ 制作者の PC
//   今までどおり何でも編集できる（エディタ・直接編集・デバッグキー）。
//   起動時と終了時に Data/ を自動で署名し直す（Data/ContentManifest.txt / .sig）。
//
// ■ プレイヤーの PC（秘密鍵が無い PC）
//   - 起動時に署名を確認し、JSON・CSV が 1byte でも違えば起動しない
//   - シーンや CSV を読むたびにも確認する（起動後のすり替え対策）
//   - 署名されていない .scene.bin などのキャッシュは使わない
//   - 強制的に実行モード。エディタ・デバッグキーは使えない

#include "Framework/Core/EngineCoreAPI.h"

#include <cstddef>
#include <string>

namespace Security::ContentIntegrity
{
	// 公開鍵がゲームに埋め込まれているか（初回の鍵作成→ビルド後に true）。
	ENGINECORE_API bool HasEmbeddedPublicKey() noexcept;

	// 制作者の PC か（正しい秘密鍵がある）。結果はプロセス中キャッシュする。
	// PROJECT1_SHIPPING=1 でビルドした場合は、制作者の PC でも false（プレイヤーとして動作確認できる）。
	ENGINECORE_API bool IsDeveloperMachine() noexcept;

	ENGINECORE_API std::wstring GetSigningKeyPath();

	// 署名鍵を新しく作る。秘密鍵を %USERPROFILE%\.Project1Dev に、公開鍵を ContentSigningPublicKey.inl に書く。
	// 作った後は EngineCore のビルドし直しが必要。既に鍵がある場合は何もしない。
	ENGINECORE_API bool CreateSigningKey(std::string& outMessage) noexcept;

	// Data/ を署名する（制作者の PC のみ）。内容が変わっていなければ書き込まない。
	ENGINECORE_API bool SignContent(std::string& outMessage) noexcept;

	// プレイヤーの PC で起動時に呼ぶ。署名と全 JSON・CSV を確認する。
	// 成功すると以降の読み込みチェック（VerifyContentBytes 等）が有効になる。
	ENGINECORE_API bool VerifyAllAndEnforce(std::string& outMessage) noexcept;

	// 読み込みごとのチェックが有効か（プレイヤーの PC で VerifyAllAndEnforce 成功後）。
	ENGINECORE_API bool IsEnforced() noexcept;

	// 読み込んだ中身が署名どおりか。チェック対象外（Data/ の外、Data/Save など）や
	// 制作者の PC では常に true。false なら読み込まずに破棄すること。
	ENGINECORE_API bool VerifyContentBytes(const std::string& pathUtf8, const void* data, std::size_t size) noexcept;
	ENGINECORE_API bool VerifyContentFile(const std::string& pathUtf8) noexcept;

	// .scene.bin などのキャッシュを信用してよいか。
	// プレイヤーの PC では、署名に含まれていて中身が一致する場合だけ true。
	ENGINECORE_API bool IsCacheFileTrusted(const std::string& pathUtf8) noexcept;
}
