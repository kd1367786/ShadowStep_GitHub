#include "Pch.h"
#include "Framework/Security/SecureStorage.h"

#include "Framework/Core/Logger.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Security/SecureCrypto.h"
#include "Framework/Security/ProtectedValue.h"
#include "Framework/Security/ContentIntegrity.h"

namespace
{
	namespace fs = std::filesystem;
	using Security::Bytes;
	using Security::Key256;

	// ---- ファイル形式 ----
	// [magic 4][version u32][generation u64][nonce 12][tag 16][ciphertext...]
	// AAD = 先頭 28byte（magic〜nonce）+ 正規化した論理パス
	constexpr std::uint8_t kMagic[4] = { 'P', '1', 'S', 'V' };
	constexpr std::uint32_t kVersion = 1;
	constexpr std::size_t kHeaderSize = 4 + 4 + 8 + Security::kGcmNonceSize;
	constexpr std::size_t kMaxSaveSize = 16u * 1024u * 1024u;

	constexpr const char* kSecureDir = "Data/Save/Secure";
	constexpr const char* kInstallKeyFile = "install.key";
	constexpr const wchar_t* kRegistryKey = L"Software\\Project1\\SecureSave";

	std::atomic<bool> g_playerMode{ false };
	std::atomic<bool> g_debugCheatsAllowed{ true };
	std::atomic<std::uint32_t> g_tamperCount{ 0 };
	std::mutex g_ioMutex;

	// ---- exe 内の秘密値 ----
	// 文字列検索で見つからないよう 2 つの配列の XOR で持ち、使う時だけ組み立てる。
	// 値を変えると既存の暗号化セーブはすべて読めなくなる（＝初期化される）。
	void BuildEmbeddedSecret(Key256& out) noexcept
	{
		static constexpr std::uint8_t a[32] = {
			0x3a, 0x91, 0x5c, 0xe7, 0x12, 0x8b, 0x40, 0xd6, 0x7f, 0x23, 0xa8, 0x5e, 0xc1, 0x09, 0x96, 0x4d,
			0xbb, 0x62, 0x1f, 0xe0, 0x35, 0x7a, 0xcd, 0x88, 0x04, 0x5b, 0xf2, 0x6e, 0x19, 0xa3, 0xd4, 0x70 };
		static constexpr std::uint8_t b[32] = {
			0xc5, 0x2e, 0x83, 0x14, 0xf9, 0x67, 0xba, 0x01, 0x9c, 0xd8, 0x4b, 0xe3, 0x26, 0x7d, 0x50, 0xaf,
			0x48, 0x9d, 0xe6, 0x31, 0xca, 0x05, 0x7e, 0x13, 0xf1, 0xac, 0x2d, 0x97, 0x64, 0x0e, 0xb9, 0x52 };
		for (std::size_t i = 0; i < out.size(); ++i)
		{
			out[i] = static_cast<std::uint8_t>(a[i] ^ b[(i * 7u) & 31u] ^ static_cast<std::uint8_t>(i * 0x3Bu));
		}
	}

	fs::path ProjectPath(const std::string& relativeUtf8)
	{
		fs::path p = Win32PathUtils::Utf8ToFsPath(relativeUtf8);
		if (p.is_relative())
		{
			const fs::path root = Win32PathUtils::GetProjectRootPath();
			if (!root.empty()) return (root / p).lexically_normal();
		}
		return p.lexically_normal();
	}

	// 論理パスを "data/csv/world1_clear.csv" の形にそろえる（AAD・判定用）。
	std::string NormalizeLogicalPath(const std::string& pathUtf8)
	{
		std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(pathUtf8.c_str());
		if (portable.empty()) portable = pathUtf8;
		portable = Win32PathUtils::NormalizeSlashes(portable);
		for (char& c : portable)
		{
			if (c == '\\') c = '/';
			else if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
		}
		while (portable.rfind("./", 0) == 0) portable.erase(0, 2);
		return portable;
	}

	std::string FileNameOf(const std::string& logical)
	{
		const std::size_t slash = logical.find_last_of('/');
		return slash == std::string::npos ? logical : logical.substr(slash + 1);
	}

	bool ReadAllBytes(const fs::path& path, Bytes& out)
	{
		std::ifstream in(path, std::ios::binary | std::ios::ate);
		if (!in) return false;
		const std::streamoff size = in.tellg();
		if (size < 0 || static_cast<std::uint64_t>(size) > kMaxSaveSize) return false;
		out.resize(static_cast<std::size_t>(size));
		in.seekg(0);
		if (!out.empty()) in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
		return static_cast<bool>(in) || in.eof();
	}

	// 一時ファイルに書いてから置き換える（途中で落ちても元のセーブが残る）。
	bool WriteAllBytesAtomic(const fs::path& path, const Bytes& data)
	{
		std::error_code ec;
		fs::create_directories(path.parent_path(), ec);
		const fs::path temp = path.wstring() + L".tmp";
		{
			std::ofstream out(temp, std::ios::binary | std::ios::trunc);
			if (!out) return false;
			if (!data.empty()) out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
			out.flush();
			if (!out) return false;
		}
		if (!::MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
		{
			fs::remove(temp, ec);
			return false;
		}
		return true;
	}

	// ---- PC/ユーザー固有の鍵（DPAPI で保護して保存） ----
	bool LoadOrCreateInstallKey(bool createIfMissing, Key256& out)
	{
		const fs::path keyPath = ProjectPath(std::string(kSecureDir) + "/" + kInstallKeyFile);
		Bytes blob;
		if (ReadAllBytes(keyPath, blob))
		{
			Bytes plain;
			if (Security::Crypto::DpapiUnprotect(blob, plain) && plain.size() == out.size())
			{
				std::copy(plain.begin(), plain.end(), out.begin());
				Security::Crypto::SecureZero(plain.data(), plain.size());
				return true;
			}
			Security::Crypto::SecureZero(plain.data(), plain.size());
			// 別PC・別ユーザーからコピーされた鍵。作り直すと既存セーブは読めなくなる（＝正しい挙動）。
			Debug::Logger::Instance().Warn("Security", "install.key could not be unlocked on this PC/user.");
			if (!createIfMissing) return false;
		}
		else if (!createIfMissing)
		{
			return false;
		}

		Bytes fresh(out.size());
		if (!Security::Crypto::Random(fresh.data(), fresh.size())) return false;
		Bytes protectedBlob;
		const bool ok = Security::Crypto::DpapiProtect(fresh, protectedBlob) && WriteAllBytesAtomic(keyPath, protectedBlob);
		if (ok) std::copy(fresh.begin(), fresh.end(), out.begin());
		Security::Crypto::SecureZero(fresh.data(), fresh.size());
		return ok;
	}

	bool DeriveSaveKey(bool createIfMissing, Key256& outKey)
	{
		Key256 install{};
		if (!LoadOrCreateInstallKey(createIfMissing, install)) return false;

		Key256 secret{};
		BuildEmbeddedSecret(secret);
		static constexpr char kLabel[] = "Project1/SecureSave/v1";
		Bytes msg(secret.begin(), secret.end());
		msg.insert(msg.end(), kLabel, kLabel + sizeof(kLabel) - 1);

		const bool ok = Security::Crypto::HmacSha256(install.data(), install.size(), msg.data(), msg.size(), outKey);
		Security::Crypto::SecureZero(install.data(), install.size());
		Security::Crypto::SecureZero(secret.data(), secret.size());
		Security::Crypto::SecureZero(msg.data(), msg.size());
		return ok;
	}

	// ---- 巻き戻し検知用の世代番号（HKCU） ----
	std::wstring GenerationValueName(const std::string& logical)
	{
		Key256 h{};
		Security::Crypto::Sha256(reinterpret_cast<const std::uint8_t*>(logical.data()), logical.size(), h);
		wchar_t buf[17]{};
		swprintf_s(buf, L"%02x%02x%02x%02x%02x%02x%02x%02x", h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7]);
		return buf;
	}

	std::uint64_t ReadStoredGeneration(const std::string& logical)
	{
		std::uint64_t value = 0;
		DWORD size = sizeof(value);
		if (::RegGetValueW(HKEY_CURRENT_USER, kRegistryKey, GenerationValueName(logical).c_str(),
			RRF_RT_REG_QWORD, nullptr, &value, &size) != ERROR_SUCCESS)
		{
			return 0;
		}
		return value;
	}

	void WriteStoredGeneration(const std::string& logical, std::uint64_t value)
	{
		HKEY key = nullptr;
		if (::RegCreateKeyExW(HKEY_CURRENT_USER, kRegistryKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
			return;
		::RegSetValueExW(key, GenerationValueName(logical).c_str(), 0, REG_QWORD,
			reinterpret_cast<const BYTE*>(&value), sizeof(value));
		::RegCloseKey(key);
	}

	void PutU32(std::uint8_t* p, std::uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = static_cast<std::uint8_t>(v >> (i * 8)); }
	void PutU64(std::uint8_t* p, std::uint64_t v) { for (int i = 0; i < 8; ++i) p[i] = static_cast<std::uint8_t>(v >> (i * 8)); }
	std::uint32_t GetU32(const std::uint8_t* p) { std::uint32_t v = 0; for (int i = 3; i >= 0; --i) v = (v << 8) | p[i]; return v; }
	std::uint64_t GetU64(const std::uint8_t* p) { std::uint64_t v = 0; for (int i = 7; i >= 0; --i) v = (v << 8) | p[i]; return v; }

	Bytes MakeAad(const std::uint8_t* header, const std::string& logical)
	{
		Bytes aad(header, header + kHeaderSize);
		aad.insert(aad.end(), logical.begin(), logical.end());
		return aad;
	}

	// 改ざんファイルは消さずに退避する（原因調査用）。次回からは初期データで始まる。
	void QuarantineFile(const fs::path& path)
	{
		std::error_code ec;
		const fs::path bad = path.wstring() + L".bad";
		fs::remove(bad, ec);
		fs::rename(path, bad, ec);
	}
}

namespace Security::Obfuscation
{
	std::uint64_t ProcessKey() noexcept
	{
		static const std::uint64_t key = []() noexcept
		{
			std::uint64_t k = 0;
			if (!Crypto::Random(reinterpret_cast<std::uint8_t*>(&k), sizeof(k)) || k == 0)
				k = 0xA5C3F00D12345678ull ^ static_cast<std::uint64_t>(::GetTickCount64()) ^ (static_cast<std::uint64_t>(::GetCurrentProcessId()) << 32);
			return k;
		}();
		return key;
	}

	void OnValueTampered() noexcept
	{
		// 毎フレーム呼ばれる可能性があるのでログは最初の数回だけ。
		static std::atomic<std::uint32_t> logged{ 0 };
		g_tamperCount.fetch_add(1);
		if (logged.fetch_add(1) < 3)
			Debug::Logger::Instance().Warn("Security", "Tamper detected: protected value in memory was modified.");
	}
}

namespace Security::SecureStorage
{
	bool IsShippingBuild() noexcept
	{
#if defined(PROJECT1_SHIPPING) && PROJECT1_SHIPPING
		return true;
#else
		return false;
#endif
	}

	bool IsLockedDown() noexcept
	{
		return IsShippingBuild() || !ContentIntegrity::IsDeveloperMachine();
	}

	void SetPlayerMode(bool playerMode) noexcept
	{
		g_playerMode.store(playerMode || IsLockedDown());
		Debug::Logger::Instance().Info("Security", "Save storage: %s",
			g_playerMode.load() ? "encrypted (Data/Save/Secure)" : "plain CSV (development)");
	}

	bool IsPlayerMode() noexcept
	{
		return IsLockedDown() || g_playerMode.load();
	}

	void SetDebugCheatsAllowed(bool allowed) noexcept
	{
		g_debugCheatsAllowed.store(allowed);
	}

	bool AreDebugCheatsAllowed() noexcept
	{
		return !IsLockedDown() && g_debugCheatsAllowed.load();
	}

	bool IsProtectedSavePath(const std::string& pathUtf8) noexcept
	{
		// Data/CSV 直下の CSV はすべてセーブ扱い（ゲーム中に書かれる可能性があるため）。
		// 実行モードでは Data/CSV には一切書き込まず、暗号化セーブへ保存する。
		// リセットデータ等のサブフォルダは初期値（読み取り専用）なので対象外。
		try
		{
			const std::string logical = NormalizeLogicalPath(pathUtf8);
			if (logical.rfind("data/csv/", 0) != 0) return false;
			const std::string rest = logical.substr(9);
			if (rest.find('/') != std::string::npos) return false;
			const std::string ext = ".csv";
			return rest.size() > ext.size() && rest.compare(rest.size() - ext.size(), ext.size(), ext) == 0;
		}
		catch (...) { return false; }
	}

	bool ShouldUseSecureSave(const std::string& pathUtf8) noexcept
	{
		return IsPlayerMode() && IsProtectedSavePath(pathUtf8);
	}

	std::string GetSecureSavePath(const std::string& pathUtf8)
	{
		const std::string logical = NormalizeLogicalPath(pathUtf8);
		std::string name = FileNameOf(logical);
		const std::size_t dot = name.find_last_of('.');
		if (dot != std::string::npos) name.resize(dot);
		return Win32PathUtils::FsPathToUtf8Generic(ProjectPath(std::string(kSecureDir) + "/" + name + ".sav"));
	}

	std::string GetDefaultDataPath(const std::string& pathUtf8)
	{
		std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(pathUtf8.c_str());
		if (portable.empty()) portable = Win32PathUtils::NormalizeSlashes(pathUtf8);
		const std::size_t slash = portable.find_last_of("/\\");
		const std::string dir = slash == std::string::npos ? std::string() : portable.substr(0, slash + 1);
		const std::string file = slash == std::string::npos ? portable : portable.substr(slash + 1);
		const std::string reset = dir + "リセットデータ/" + file; // /utf-8 でビルドしているので UTF-8 のまま
		std::error_code ec;
		if (fs::exists(ProjectPath(reset), ec) && !ec) return reset;
		return portable;
	}

	SecureReadResult ReadSecure(const std::string& pathUtf8, std::string& outData) noexcept
	{
		outData.clear();
		try
		{
			std::lock_guard<std::mutex> lock(g_ioMutex);
			const std::string logical = NormalizeLogicalPath(pathUtf8);
			const fs::path savePath = Win32PathUtils::Utf8ToFsPath(GetSecureSavePath(pathUtf8));

			std::error_code ec;
			if (!fs::exists(savePath, ec)) return SecureReadResult::NotFound;

			Bytes file;
			if (!ReadAllBytes(savePath, file)) return SecureReadResult::IoError;

			auto fail = [&](SecureReadResult result, const char* why)
			{
				Debug::Logger::Instance().Warn("Security", "Save rejected (%s): %s -> starting from default data.",
					why, logical.c_str());
				QuarantineFile(savePath);
				ReportTamper(why);
				return result;
			};

			if (file.size() < kHeaderSize + kGcmTagSize || std::memcmp(file.data(), kMagic, 4) != 0)
				return fail(SecureReadResult::Tampered, "bad header");
			if (GetU32(file.data() + 4) != kVersion)
				return fail(SecureReadResult::Tampered, "unknown version");

			const std::uint64_t generation = GetU64(file.data() + 8);
			std::uint8_t nonce[kGcmNonceSize];
			std::memcpy(nonce, file.data() + 16, kGcmNonceSize);
			std::uint8_t tag[kGcmTagSize];
			std::memcpy(tag, file.data() + kHeaderSize, kGcmTagSize);
			const std::uint8_t* cipher = file.data() + kHeaderSize + kGcmTagSize;
			const std::size_t cipherSize = file.size() - kHeaderSize - kGcmTagSize;

			Key256 key{};
			if (!DeriveSaveKey(false, key))
				return fail(SecureReadResult::Tampered, "key unavailable");

			const Bytes aad = MakeAad(file.data(), logical);
			Bytes plain;
			const bool ok = Crypto::AesGcmDecrypt(key, nonce, aad.data(), aad.size(), cipher, cipherSize, tag, plain);
			Crypto::SecureZero(key.data(), key.size());
			if (!ok) return fail(SecureReadResult::Tampered, "authentication failed");

			// 書き込み時は「ファイル → レジストリ」の順なので、ファイルの方が新しいのは正常（途中で落ちた等）。
			const std::uint64_t stored = ReadStoredGeneration(logical);
			if (generation < stored)
			{
				Crypto::SecureZero(plain.data(), plain.size());
				return fail(SecureReadResult::RolledBack, "rollback detected");
			}
			if (generation > stored) WriteStoredGeneration(logical, generation);

			outData.assign(reinterpret_cast<const char*>(plain.data()), plain.size());
			Crypto::SecureZero(plain.data(), plain.size());
			return SecureReadResult::Ok;
		}
		catch (...)
		{
			return SecureReadResult::IoError;
		}
	}

	bool WriteSecure(const std::string& pathUtf8, const std::string& data) noexcept
	{
		try
		{
			if (data.size() > kMaxSaveSize) return false;
			std::lock_guard<std::mutex> lock(g_ioMutex);
			const std::string logical = NormalizeLogicalPath(pathUtf8);
			const fs::path savePath = Win32PathUtils::Utf8ToFsPath(GetSecureSavePath(pathUtf8));

			Key256 key{};
			if (!DeriveSaveKey(true, key)) return false;

			const std::uint64_t generation = ReadStoredGeneration(logical) + 1;

			Bytes file(kHeaderSize + kGcmTagSize);
			std::memcpy(file.data(), kMagic, 4);
			PutU32(file.data() + 4, kVersion);
			PutU64(file.data() + 8, generation);
			std::uint8_t nonce[kGcmNonceSize];
			if (!Crypto::Random(nonce, sizeof(nonce))) { Crypto::SecureZero(key.data(), key.size()); return false; }
			std::memcpy(file.data() + 16, nonce, kGcmNonceSize);

			const Bytes aad = MakeAad(file.data(), logical);
			Bytes cipher;
			std::uint8_t tag[kGcmTagSize];
			const bool ok = Crypto::AesGcmEncrypt(key, nonce, aad.data(), aad.size(),
				reinterpret_cast<const std::uint8_t*>(data.data()), data.size(), cipher, tag);
			Crypto::SecureZero(key.data(), key.size());
			if (!ok) return false;

			std::memcpy(file.data() + kHeaderSize, tag, kGcmTagSize);
			file.insert(file.end(), cipher.begin(), cipher.end());

			if (!WriteAllBytesAtomic(savePath, file)) return false;
			WriteStoredGeneration(logical, generation);
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	int DeleteAllSecureSaves() noexcept
	{
		try
		{
			std::lock_guard<std::mutex> lock(g_ioMutex);
			int removed = 0;
			std::error_code ec;
			for (const auto& entry : fs::directory_iterator(ProjectPath(kSecureDir), ec))
			{
				if (entry.path().extension() == L".sav" && fs::remove(entry.path(), ec)) ++removed;
			}
			return removed;
		}
		catch (...) { return 0; }
	}

	std::uint32_t GetTamperDetectionCount() noexcept
	{
		return g_tamperCount.load();
	}

	void ReportTamper(const char* what) noexcept
	{
		g_tamperCount.fetch_add(1);
		Debug::Logger::Instance().Warn("Security", "Tamper detected: %s", what ? what : "(unknown)");
	}

	const char* ToString(SecureReadResult result) noexcept
	{
		switch (result)
		{
		case SecureReadResult::Ok: return "Ok";
		case SecureReadResult::NotFound: return "NotFound";
		case SecureReadResult::Tampered: return "Tampered";
		case SecureReadResult::RolledBack: return "RolledBack";
		case SecureReadResult::IoError: return "IoError";
		}
		return "?";
	}
}
