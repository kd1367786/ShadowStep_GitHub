#pragma once

// Windows 標準の暗号 API（BCrypt / DPAPI）だけで作った暗号ユーティリティ。
// 外部ライブラリは使わない。
//
//   AES-256-GCM : 暗号化 + 改ざん検知（1bit でも書き換えると復号に失敗する）
//   HMAC-SHA256 : 鍵の導出・ハッシュ
//   DPAPI       : Windows ユーザーに紐づく保護（別PC・別ユーザーへコピーしたデータは復号できない）

#include "Framework/Core/EngineCoreAPI.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace Security
{
	using Bytes = std::vector<std::uint8_t>;
	using Key256 = std::array<std::uint8_t, 32>;

	inline constexpr std::size_t kGcmNonceSize = 12;
	inline constexpr std::size_t kGcmTagSize = 16;

	namespace Crypto
	{
		// 暗号学的に安全な乱数（BCryptGenRandom）。
		ENGINECORE_API bool Random(std::uint8_t* out, std::size_t size) noexcept;

		ENGINECORE_API bool HmacSha256(const std::uint8_t* key, std::size_t keySize,
			const std::uint8_t* data, std::size_t dataSize, Key256& out) noexcept;

		ENGINECORE_API bool Sha256(const std::uint8_t* data, std::size_t dataSize, Key256& out) noexcept;

		// AES-256-GCM。aad は暗号化はしないが改ざん検知の対象にする追加データ（ファイルパス等）。
		ENGINECORE_API bool AesGcmEncrypt(const Key256& key,
			const std::uint8_t (&nonce)[kGcmNonceSize],
			const std::uint8_t* aad, std::size_t aadSize,
			const std::uint8_t* plain, std::size_t plainSize,
			Bytes& outCipher, std::uint8_t (&outTag)[kGcmTagSize]) noexcept;

		// 改ざん・鍵違い・AAD違いのときは false を返す。
		ENGINECORE_API bool AesGcmDecrypt(const Key256& key,
			const std::uint8_t (&nonce)[kGcmNonceSize],
			const std::uint8_t* aad, std::size_t aadSize,
			const std::uint8_t* cipher, std::size_t cipherSize,
			const std::uint8_t (&tag)[kGcmTagSize],
			Bytes& outPlain) noexcept;

		// DPAPI（CurrentUser スコープ）。
		ENGINECORE_API bool DpapiProtect(const Bytes& plain, Bytes& outBlob) noexcept;
		ENGINECORE_API bool DpapiUnprotect(const Bytes& blob, Bytes& outPlain) noexcept;

		// 使い終わった鍵をメモリから消す（最適化で消されない）。
		ENGINECORE_API void SecureZero(void* data, std::size_t size) noexcept;
	}
}
