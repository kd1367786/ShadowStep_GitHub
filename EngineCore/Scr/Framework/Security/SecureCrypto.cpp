#include "Pch.h"
#include "Framework/Security/SecureCrypto.h"

#include <bcrypt.h>
#include <wincrypt.h>
#include <dpapi.h>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "crypt32.lib")

namespace
{
	constexpr bool NtOk(NTSTATUS status) { return status >= 0; }

	// アルゴリズムハンドルは作成コストが高いので、プロセス中で使い回す（BCrypt はスレッドセーフ）。
	BCRYPT_ALG_HANDLE OpenAlg(LPCWSTR alg, ULONG flags)
	{
		BCRYPT_ALG_HANDLE h = nullptr;
		if (!NtOk(BCryptOpenAlgorithmProvider(&h, alg, nullptr, flags))) return nullptr;
		return h;
	}

	BCRYPT_ALG_HANDLE AesGcmAlg()
	{
		static BCRYPT_ALG_HANDLE h = []() -> BCRYPT_ALG_HANDLE
		{
			BCRYPT_ALG_HANDLE alg = OpenAlg(BCRYPT_AES_ALGORITHM, 0);
			if (!alg) return nullptr;
			if (!NtOk(BCryptSetProperty(alg, BCRYPT_CHAINING_MODE,
				reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
				static_cast<ULONG>(sizeof(BCRYPT_CHAIN_MODE_GCM)), 0)))
			{
				BCryptCloseAlgorithmProvider(alg, 0);
				return nullptr;
			}
			return alg;
		}();
		return h;
	}

	BCRYPT_ALG_HANDLE HmacAlg()
	{
		static BCRYPT_ALG_HANDLE h = OpenAlg(BCRYPT_SHA256_ALGORITHM, BCRYPT_ALG_HANDLE_HMAC_FLAG);
		return h;
	}

	BCRYPT_ALG_HANDLE ShaAlg()
	{
		static BCRYPT_ALG_HANDLE h = OpenAlg(BCRYPT_SHA256_ALGORITHM, 0);
		return h;
	}

	struct KeyHandle
	{
		BCRYPT_KEY_HANDLE h = nullptr;
		~KeyHandle() { if (h) BCryptDestroyKey(h); }
	};

	bool MakeAesKey(const Security::Key256& key, KeyHandle& out)
	{
		BCRYPT_ALG_HANDLE alg = AesGcmAlg();
		if (!alg) return false;
		return NtOk(BCryptGenerateSymmetricKey(alg, &out.h, nullptr, 0,
			const_cast<PUCHAR>(key.data()), static_cast<ULONG>(key.size()), 0));
	}

	bool Hash(BCRYPT_ALG_HANDLE alg, const std::uint8_t* key, std::size_t keySize,
		const std::uint8_t* data, std::size_t dataSize, Security::Key256& out)
	{
		if (!alg) return false;
		BCRYPT_HASH_HANDLE hash = nullptr;
		if (!NtOk(BCryptCreateHash(alg, &hash, nullptr, 0,
			const_cast<PUCHAR>(key), static_cast<ULONG>(keySize), 0))) return false;
		bool ok = NtOk(BCryptHashData(hash, const_cast<PUCHAR>(data), static_cast<ULONG>(dataSize), 0));
		ok = ok && NtOk(BCryptFinishHash(hash, out.data(), static_cast<ULONG>(out.size()), 0));
		BCryptDestroyHash(hash);
		return ok;
	}
}

namespace Security::Crypto
{
	bool Random(std::uint8_t* out, std::size_t size) noexcept
	{
		if (!out || size == 0) return size == 0;
		return NtOk(BCryptGenRandom(nullptr, out, static_cast<ULONG>(size), BCRYPT_USE_SYSTEM_PREFERRED_RNG));
	}

	bool HmacSha256(const std::uint8_t* key, std::size_t keySize,
		const std::uint8_t* data, std::size_t dataSize, Key256& out) noexcept
	{
		return Hash(HmacAlg(), key, keySize, data, dataSize, out);
	}

	bool Sha256(const std::uint8_t* data, std::size_t dataSize, Key256& out) noexcept
	{
		return Hash(ShaAlg(), nullptr, 0, data, dataSize, out);
	}

	bool AesGcmEncrypt(const Key256& key,
		const std::uint8_t (&nonce)[kGcmNonceSize],
		const std::uint8_t* aad, std::size_t aadSize,
		const std::uint8_t* plain, std::size_t plainSize,
		Bytes& outCipher, std::uint8_t (&outTag)[kGcmTagSize]) noexcept
	{
		try
		{
			KeyHandle k;
			if (!MakeAesKey(key, k)) return false;

			BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
			BCRYPT_INIT_AUTH_MODE_INFO(info);
			info.pbNonce = const_cast<PUCHAR>(nonce);
			info.cbNonce = static_cast<ULONG>(kGcmNonceSize);
			info.pbAuthData = const_cast<PUCHAR>(aad);
			info.cbAuthData = static_cast<ULONG>(aadSize);
			info.pbTag = outTag;
			info.cbTag = static_cast<ULONG>(kGcmTagSize);

			outCipher.resize(plainSize);
			ULONG written = 0;
			const NTSTATUS st = BCryptEncrypt(k.h, const_cast<PUCHAR>(plain), static_cast<ULONG>(plainSize),
				&info, nullptr, 0, outCipher.empty() ? nullptr : outCipher.data(),
				static_cast<ULONG>(outCipher.size()), &written, 0);
			if (!NtOk(st)) return false;
			outCipher.resize(written);
			return true;
		}
		catch (...) { return false; }
	}

	bool AesGcmDecrypt(const Key256& key,
		const std::uint8_t (&nonce)[kGcmNonceSize],
		const std::uint8_t* aad, std::size_t aadSize,
		const std::uint8_t* cipher, std::size_t cipherSize,
		const std::uint8_t (&tag)[kGcmTagSize],
		Bytes& outPlain) noexcept
	{
		try
		{
			KeyHandle k;
			if (!MakeAesKey(key, k)) return false;

			BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
			BCRYPT_INIT_AUTH_MODE_INFO(info);
			info.pbNonce = const_cast<PUCHAR>(nonce);
			info.cbNonce = static_cast<ULONG>(kGcmNonceSize);
			info.pbAuthData = const_cast<PUCHAR>(aad);
			info.cbAuthData = static_cast<ULONG>(aadSize);
			info.pbTag = const_cast<PUCHAR>(tag);
			info.cbTag = static_cast<ULONG>(kGcmTagSize);

			outPlain.resize(cipherSize);
			ULONG written = 0;
			const NTSTATUS st = BCryptDecrypt(k.h, const_cast<PUCHAR>(cipher), static_cast<ULONG>(cipherSize),
				&info, nullptr, 0, outPlain.empty() ? nullptr : outPlain.data(),
				static_cast<ULONG>(outPlain.size()), &written, 0);
			if (!NtOk(st))
			{
				// STATUS_AUTH_TAG_MISMATCH: 改ざん、鍵違い、AAD違い。
				SecureZero(outPlain.data(), outPlain.size());
				outPlain.clear();
				return false;
			}
			outPlain.resize(written);
			return true;
		}
		catch (...) { return false; }
	}

	bool DpapiProtect(const Bytes& plain, Bytes& outBlob) noexcept
	{
		try
		{
			DATA_BLOB in{ static_cast<DWORD>(plain.size()), const_cast<BYTE*>(plain.data()) };
			DATA_BLOB out{};
			if (!CryptProtectData(&in, L"Project1SecureSave", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
				return false;
			outBlob.assign(out.pbData, out.pbData + out.cbData);
			LocalFree(out.pbData);
			return true;
		}
		catch (...) { return false; }
	}

	bool DpapiUnprotect(const Bytes& blob, Bytes& outPlain) noexcept
	{
		try
		{
			DATA_BLOB in{ static_cast<DWORD>(blob.size()), const_cast<BYTE*>(blob.data()) };
			DATA_BLOB out{};
			if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
				return false;
			outPlain.assign(out.pbData, out.pbData + out.cbData);
			SecureZeroMemory(out.pbData, out.cbData);
			LocalFree(out.pbData);
			return true;
		}
		catch (...) { return false; }
	}

	void SecureZero(void* data, std::size_t size) noexcept
	{
		if (data && size) SecureZeroMemory(data, size);
	}
}
