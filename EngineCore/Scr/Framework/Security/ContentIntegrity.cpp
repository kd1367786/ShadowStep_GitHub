#include "Pch.h"
#include "Framework/Security/ContentIntegrity.h"

#include "Framework/Core/Logger.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Security/ContentSigningPublicKey.inl"
#include "Framework/Security/SecureCrypto.h"
#include "Framework/Security/SecureStorage.h"

#include <bcrypt.h>

#pragma comment(lib, "bcrypt.lib")

namespace
{
	namespace fs = std::filesystem;
	using Security::Bytes;
	using Security::Key256;

	constexpr const char* kManifestPath = "Data/ContentManifest.txt";
	constexpr const char* kSignaturePath = "Data/ContentManifest.sig";
	constexpr const char* kManifestHeader = "P1CONTENT 1";
	constexpr std::size_t kSignatureSize = 64;           // ECDSA P-256 (r||s)
	constexpr std::size_t kPublicBlobSize = 8 + 64;      // BCRYPT_ECCKEY_BLOB + X + Y
	constexpr std::size_t kPrivateBlobSize = 8 + 96;     // + d
	constexpr std::uint64_t kMaxContentFileBytes = 512ull * 1024ull * 1024ull;

	struct Entry
	{
		Key256 hash{};
		std::uint64_t size = 0;
		bool required = false; // JSON・CSV は必須。.bin 等はキャッシュ扱い（一致しなければ使わないだけ）
	};

	std::atomic<bool> g_enforced{ false };
	std::unordered_map<std::string, Entry> g_entries; // key = 小文字の相対パス。enforce 前に一度だけ組み立てる

	constexpr bool NtOk(NTSTATUS s) { return s >= 0; }

	BCRYPT_ALG_HANDLE EcdsaAlg()
	{
		static BCRYPT_ALG_HANDLE h = []() -> BCRYPT_ALG_HANDLE
		{
			BCRYPT_ALG_HANDLE alg = nullptr;
			return NtOk(BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0)) ? alg : nullptr;
		}();
		return h;
	}

	struct KeyHandle
	{
		BCRYPT_KEY_HANDLE h = nullptr;
		~KeyHandle() { if (h) BCryptDestroyKey(h); }
	};

	bool ImportKey(LPCWSTR blobType, const std::uint8_t* blob, std::size_t size, KeyHandle& out)
	{
		BCRYPT_ALG_HANDLE alg = EcdsaAlg();
		if (!alg || !blob || size == 0) return false;
		return NtOk(BCryptImportKeyPair(alg, nullptr, blobType, &out.h,
			const_cast<PUCHAR>(blob), static_cast<ULONG>(size), 0));
	}

	bool ExportKey(BCRYPT_KEY_HANDLE key, LPCWSTR blobType, Bytes& out)
	{
		ULONG size = 0;
		if (!NtOk(BCryptExportKey(key, nullptr, blobType, nullptr, 0, &size, 0))) return false;
		out.resize(size);
		return NtOk(BCryptExportKey(key, nullptr, blobType, out.data(), size, &size, 0)) && (out.resize(size), true);
	}

	bool EmbeddedPublicKeyValid()
	{
		using namespace Security::ContentIntegrity::Detail;
		return kPublicKeyBlobSize == kPublicBlobSize;
	}

	bool VerifySignature(const Key256& digest, const Bytes& signature)
	{
		using namespace Security::ContentIntegrity::Detail;
		if (!EmbeddedPublicKeyValid() || signature.size() != kSignatureSize) return false;
		KeyHandle key;
		if (!ImportKey(BCRYPT_ECCPUBLIC_BLOB, kPublicKeyBlob, kPublicKeyBlobSize, key)) return false;
		return NtOk(BCryptVerifySignature(key.h, nullptr, const_cast<PUCHAR>(digest.data()), static_cast<ULONG>(digest.size()),
			const_cast<PUCHAR>(signature.data()), static_cast<ULONG>(signature.size()), 0));
	}

	fs::path ProjectRoot()
	{
		fs::path root = Win32PathUtils::GetProjectRootPath();
		if (root.empty()) root = fs::current_path();
		return root.lexically_normal();
	}

	bool ReadAllBytes(const fs::path& path, Bytes& out)
	{
		std::ifstream in(path, std::ios::binary | std::ios::ate);
		if (!in) return false;
		const std::streamoff size = in.tellg();
		if (size < 0 || static_cast<std::uint64_t>(size) > kMaxContentFileBytes) return false;
		out.resize(static_cast<std::size_t>(size));
		in.seekg(0);
		if (!out.empty()) in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
		return static_cast<bool>(in) || in.eof();
	}

	bool WriteAllBytes(const fs::path& path, const void* data, std::size_t size)
	{
		std::error_code ec;
		if (!path.parent_path().empty()) fs::create_directories(path.parent_path(), ec);
		const fs::path temp = path.wstring() + L".tmp";
		{
			std::ofstream out(temp, std::ios::binary | std::ios::trunc);
			if (!out) return false;
			if (size) out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
			if (!out) return false;
		}
		if (!::MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
		{
			fs::remove(temp, ec);
			return false;
		}
		return true;
	}

	std::string ToLowerAscii(std::string s)
	{
		for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
		return s;
	}

	bool EndsWith(const std::string& s, const char* suffix)
	{
		const std::size_t n = std::strlen(suffix);
		return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
	}

	// "data/stage/scn_stage1-1.json" の形（プロジェクトルート相対・小文字・/区切り）。
	// プロジェクト外のパスは空文字を返す。
	std::string NormalizeKey(const std::string& pathUtf8)
	{
		std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(pathUtf8.c_str());
		if (portable.empty()) portable = pathUtf8;
		for (char& c : portable) if (c == '\\') c = '/';
		while (portable.rfind("./", 0) == 0) portable.erase(0, 2);
		if (portable.size() >= 2 && portable[1] == ':') return std::string(); // 絶対パス = プロジェクト外
		if (portable.rfind("../", 0) == 0) return std::string();
		return ToLowerAscii(portable);
	}

	// 署名の対象にするか（プレイヤーが書き換えても困らない・実行中に書かれるものは外す）。
	bool IsCoveredKey(const std::string& key)
	{
		if (key.rfind("data/", 0) != 0) return false;
		if (key.rfind("data/save/", 0) == 0) return false;        // ユーザー設定・暗号化セーブ
		if (key == "data/launchsettings.json") return false;      // プレイヤーの PC では無視される
		if (key == "data/contentmanifest.txt" || key == "data/contentmanifest.sig") return false;
		if (EndsWith(key, ".meta") || EndsWith(key, ".tmp") || EndsWith(key, ".bad")) return false;
		return true;
	}

	bool IsRequiredKey(const std::string& key)
	{
		return EndsWith(key, ".json") || EndsWith(key, ".csv");
	}

	std::string HexOf(const Key256& h)
	{
		static const char* digits = "0123456789abcdef";
		std::string s(64, '0');
		for (std::size_t i = 0; i < h.size(); ++i)
		{
			s[i * 2] = digits[h[i] >> 4];
			s[i * 2 + 1] = digits[h[i] & 15];
		}
		return s;
	}

	bool ParseHex(const std::string& s, Key256& out)
	{
		if (s.size() != 64) return false;
		auto nib = [](char c) -> int
		{
			if (c >= '0' && c <= '9') return c - '0';
			if (c >= 'a' && c <= 'f') return c - 'a' + 10;
			return -1;
		};
		for (std::size_t i = 0; i < 32; ++i)
		{
			const int hi = nib(s[i * 2]), lo = nib(s[i * 2 + 1]);
			if (hi < 0 || lo < 0) return false;
			out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
		}
		return true;
	}

	struct ScannedFile
	{
		std::string relative; // 元の大文字小文字のまま
		std::string key;
		fs::path path;
	};

	std::vector<ScannedFile> ScanDataFiles(const fs::path& root)
	{
		std::vector<ScannedFile> files;
		std::error_code ec;
		const fs::path dataDir = root / "Data";
		for (fs::recursive_directory_iterator it(dataDir, fs::directory_options::skip_permission_denied, ec), end;
			!ec && it != end; it.increment(ec))
		{
			if (!it->is_regular_file(ec)) continue;
			std::string relative = Win32PathUtils::FsPathToUtf8Generic(fs::relative(it->path(), root, ec));
			if (ec) { ec.clear(); continue; }
			for (char& c : relative) if (c == '\\') c = '/';
			std::string key = ToLowerAscii(relative);
			if (!IsCoveredKey(key)) continue;
			files.push_back({ std::move(relative), std::move(key), it->path() });
		}
		std::sort(files.begin(), files.end(), [](const ScannedFile& a, const ScannedFile& b) { return a.key < b.key; });
		return files;
	}

	bool BuildManifest(const fs::path& root, std::string& outText, std::string& outError)
	{
		std::ostringstream text;
		text << kManifestHeader << '\n';
		for (const ScannedFile& f : ScanDataFiles(root))
		{
			Bytes bytes;
			if (!ReadAllBytes(f.path, bytes)) { outError = "cannot read " + f.relative; return false; }
			Key256 h{};
			if (!Security::Crypto::Sha256(bytes.data(), bytes.size(), h)) { outError = "hash failed"; return false; }
			text << HexOf(h) << '\t' << bytes.size() << '\t' << (IsRequiredKey(f.key) ? 'R' : 'C') << '\t' << f.relative << '\n';
		}
		outText = text.str();
		return true;
	}

	bool ParseManifest(const std::string& text, std::unordered_map<std::string, Entry>& out)
	{
		std::istringstream in(text);
		std::string line;
		if (!std::getline(in, line) || line != kManifestHeader) return false;
		while (std::getline(in, line))
		{
			if (line.empty()) continue;
			const std::size_t t1 = line.find('\t');
			const std::size_t t2 = t1 == std::string::npos ? t1 : line.find('\t', t1 + 1);
			const std::size_t t3 = t2 == std::string::npos ? t2 : line.find('\t', t2 + 1);
			if (t3 == std::string::npos) return false;
			Entry e;
			if (!ParseHex(line.substr(0, t1), e.hash)) return false;
			e.size = std::strtoull(line.substr(t1 + 1, t2 - t1 - 1).c_str(), nullptr, 10);
			e.required = line.substr(t2 + 1, t3 - t2 - 1) == "R";
			out[ToLowerAscii(line.substr(t3 + 1))] = e;
		}
		return true;
	}

	bool LoadPrivateKey(KeyHandle& out)
	{
		Bytes blob;
		if (!ReadAllBytes(fs::path(Security::ContentIntegrity::GetSigningKeyPath()), blob)) return false;
		const bool ok = blob.size() == kPrivateBlobSize && ImportKey(BCRYPT_ECCPRIVATE_BLOB, blob.data(), blob.size(), out);
		Security::Crypto::SecureZero(blob.data(), blob.size());
		return ok;
	}

	bool WritePublicKeySource(const fs::path& root, const Bytes& publicBlob)
	{
		std::ostringstream src;
		src << "// 自動生成ファイル（ContentIntegrity::CreateSigningKey が書き換える）。手で編集しないこと。\n"
			<< "// ゲームの中身の署名を確認するための公開鍵（BCRYPT_ECCPUBLIC_BLOB, ECDSA P-256）。\n"
			<< "// 公開鍵なので、配布物に含まれても問題ない。\n"
			<< "#pragma once\n"
			<< "namespace Security::ContentIntegrity::Detail\n{\n"
			<< "\tinline constexpr unsigned char kPublicKeyBlob[] = {";
		for (std::size_t i = 0; i < publicBlob.size(); ++i)
		{
			if (i % 16 == 0) src << "\n\t\t";
			char buf[8];
			std::snprintf(buf, sizeof(buf), "0x%02x,", publicBlob[i]);
			src << buf;
		}
		src << "\n\t};\n\tinline constexpr unsigned int kPublicKeyBlobSize = " << publicBlob.size() << ";\n}\n";
		const std::string text = src.str();
		return WriteAllBytes(root / "EngineCore" / "Scr" / "Framework" / "Security" / "ContentSigningPublicKey.inl",
			text.data(), text.size());
	}

	void ReportContentTamper(const std::string& key, const char* why)
	{
		Debug::Logger::Instance().Warn("Security", "Content rejected (%s): %s", why, key.c_str());
		Security::SecureStorage::ReportTamper("game content modified");
	}
}

namespace Security::ContentIntegrity
{
	bool HasEmbeddedPublicKey() noexcept
	{
		return EmbeddedPublicKeyValid();
	}

	std::wstring GetSigningKeyPath()
	{
		const auto envDir = [](const wchar_t* name) -> fs::path
		{
			wchar_t buf[MAX_PATH]{};
			const DWORD n = ::GetEnvironmentVariableW(name, buf, MAX_PATH);
			return (n > 0 && n < MAX_PATH) ? fs::path(buf) : fs::path();
		};
		// 置き場所は %USERPROFILE%\.Project1Dev\content_signing.key。
		// 以前は %APPDATA% に置いていたが、ストアアプリ（MSIX）から起動したツールが書いた %APPDATA% のファイルは
		// そのアプリ専用の仮想フォルダへ振り替えられ、VS から起動した Project1.exe からは見えなくなる。
		// その結果「鍵が無い = プレイヤーの PC」と判定され、実行モードからエディタへ戻れなくなっていた。
		// ユーザーフォルダ直下は振り替えの対象外なので、どこから起動しても同じファイルが見える。
		std::error_code ec;
		const fs::path userProfile = envDir(L"USERPROFILE");
		const fs::path preferred = (userProfile.empty() ? fs::path(L".") : userProfile) / L".Project1Dev" / L"content_signing.key";
		if (fs::exists(preferred, ec)) return preferred.wstring();
		// 旧パス（%APPDATA%\Project1Dev）にだけある場合は、そちらを使う。
		const fs::path appData = envDir(L"APPDATA");
		if (!appData.empty())
		{
			const fs::path legacy = appData / L"Project1Dev" / L"content_signing.key";
			if (fs::exists(legacy, ec)) return legacy.wstring();
		}
		// どちらにも無ければ、新しく作る場所を返す。
		return preferred.wstring();
	}

	bool IsDeveloperMachine() noexcept
	{
		static const bool developer = []() noexcept
		{
			try
			{
				if (SecureStorage::IsShippingBuild()) return false;
				if (!EmbeddedPublicKeyValid())
				{
					// 鍵がまだ作られていないビルド。保護できないので制作者扱い（ログで知らせる）。
					Debug::Logger::Instance().Warn("Security",
						"No content signing key is embedded. Run Project1.exe --create-signing-key and rebuild.");
					return true;
				}
				KeyHandle key;
				if (!LoadPrivateKey(key)) return false;
				Bytes pub;
				if (!ExportKey(key.h, BCRYPT_ECCPUBLIC_BLOB, pub)) return false;
				return pub.size() == Detail::kPublicKeyBlobSize &&
					std::memcmp(pub.data(), Detail::kPublicKeyBlob, pub.size()) == 0;
			}
			catch (...) { return false; }
		}();
		return developer;
	}

	bool CreateSigningKey(std::string& outMessage) noexcept
	{
		try
		{
			const fs::path root = ProjectRoot();
			const fs::path keyPath(GetSigningKeyPath());
			KeyHandle key;
			bool created = false;
			if (!LoadPrivateKey(key))
			{
				std::error_code ec;
				if (fs::exists(keyPath, ec)) { outMessage = "Signing key file exists but is invalid: " + Win32PathUtils::FsPathToUtf8Generic(keyPath); return false; }
				if (!NtOk(BCryptGenerateKeyPair(EcdsaAlg(), &key.h, 256, 0)) || !NtOk(BCryptFinalizeKeyPair(key.h, 0)))
				{
					outMessage = "Failed to generate key pair.";
					return false;
				}
				Bytes priv;
				if (!ExportKey(key.h, BCRYPT_ECCPRIVATE_BLOB, priv) || !WriteAllBytes(keyPath, priv.data(), priv.size()))
				{
					outMessage = "Failed to write signing key.";
					return false;
				}
				Crypto::SecureZero(priv.data(), priv.size());
				created = true;
			}

			Bytes pub;
			if (!ExportKey(key.h, BCRYPT_ECCPUBLIC_BLOB, pub)) { outMessage = "Failed to export public key."; return false; }
			const bool embeddedMatches = EmbeddedPublicKeyValid() && pub.size() == Detail::kPublicKeyBlobSize &&
				std::memcmp(pub.data(), Detail::kPublicKeyBlob, pub.size()) == 0;
			if (embeddedMatches)
			{
				outMessage = "Signing key already set up: " + Win32PathUtils::FsPathToUtf8Generic(keyPath);
				return true;
			}
			if (!WritePublicKeySource(root, pub)) { outMessage = "Failed to write ContentSigningPublicKey.inl."; return false; }
			outMessage = std::string(created ? "Created signing key: " : "Using existing signing key: ") +
				Win32PathUtils::FsPathToUtf8Generic(keyPath) +
				"\nContentSigningPublicKey.inl was updated. Rebuild EngineCore.";
			return true;
		}
		catch (...)
		{
			outMessage = "Exception while creating signing key.";
			return false;
		}
	}

	bool SignContent(std::string& outMessage) noexcept
	{
		try
		{
			if (!EmbeddedPublicKeyValid()) { outMessage = "No public key embedded (run --create-signing-key and rebuild)."; return false; }
			KeyHandle key;
			if (!LoadPrivateKey(key)) { outMessage = "Signing key not found on this PC."; return false; }

			const fs::path root = ProjectRoot();
			std::string manifest, error;
			if (!BuildManifest(root, manifest, error)) { outMessage = "Manifest failed: " + error; return false; }

			Key256 digest{};
			if (!Crypto::Sha256(reinterpret_cast<const std::uint8_t*>(manifest.data()), manifest.size(), digest))
			{
				outMessage = "hash failed";
				return false;
			}

			// 変わっていなければ書かない（毎回ファイル日時が変わらないように）。
			Bytes oldManifest, oldSig;
			if (ReadAllBytes(root / kManifestPath, oldManifest) && ReadAllBytes(root / kSignaturePath, oldSig) &&
				std::string(oldManifest.begin(), oldManifest.end()) == manifest && VerifySignature(digest, oldSig))
			{
				outMessage = "Content signature is up to date.";
				return true;
			}

			Bytes sig(kSignatureSize);
			ULONG written = 0;
			if (!NtOk(BCryptSignHash(key.h, nullptr, digest.data(), static_cast<ULONG>(digest.size()),
				sig.data(), static_cast<ULONG>(sig.size()), &written, 0)) || written != kSignatureSize)
			{
				outMessage = "Signing failed.";
				return false;
			}
			if (!VerifySignature(digest, sig)) { outMessage = "Signature self-check failed (key mismatch)."; return false; }

			if (!WriteAllBytes(root / kManifestPath, manifest.data(), manifest.size()) ||
				!WriteAllBytes(root / kSignaturePath, sig.data(), sig.size()))
			{
				outMessage = "Failed to write manifest.";
				return false;
			}
			const auto lines = std::count(manifest.begin(), manifest.end(), '\n') - 1;
			outMessage = "Signed " + std::to_string(lines) + " content file(s).";
			return true;
		}
		catch (...)
		{
			outMessage = "Exception while signing content.";
			return false;
		}
	}

	bool VerifyAllAndEnforce(std::string& outMessage) noexcept
	{
		try
		{
			if (!EmbeddedPublicKeyValid()) { outMessage = "このゲームには署名の公開鍵が入っていません。"; return false; }
			const fs::path root = ProjectRoot();

			Bytes manifestBytes, sig;
			if (!ReadAllBytes(root / kManifestPath, manifestBytes) || !ReadAllBytes(root / kSignaturePath, sig))
			{
				outMessage = "ゲームデータの署名ファイル（Data/ContentManifest）が見つかりません。";
				return false;
			}
			Key256 digest{};
			Crypto::Sha256(manifestBytes.data(), manifestBytes.size(), digest);
			if (!VerifySignature(digest, sig))
			{
				outMessage = "ゲームデータの署名が正しくありません。";
				return false;
			}

			std::unordered_map<std::string, Entry> entries;
			if (!ParseManifest(std::string(manifestBytes.begin(), manifestBytes.end()), entries))
			{
				outMessage = "ゲームデータの署名ファイルが壊れています。";
				return false;
			}

			// 署名にある JSON・CSV が全部そろっていて、中身が一致するか。
			for (const auto& [key, entry] : entries)
			{
				if (!entry.required) continue;
				Bytes bytes;
				Key256 h{};
				if (!ReadAllBytes(root / Win32PathUtils::Utf8ToFsPath(key), bytes))
				{
					outMessage = "ゲームデータが見つかりません: " + key;
					return false;
				}
				Crypto::Sha256(bytes.data(), bytes.size(), h);
				if (bytes.size() != entry.size || h != entry.hash)
				{
					outMessage = "ゲームデータが変更されています: " + key;
					return false;
				}
			}
			// 署名に無い JSON・CSV が追加されていないか。
			for (const ScannedFile& f : ScanDataFiles(root))
			{
				if (IsRequiredKey(f.key) && entries.find(f.key) == entries.end())
				{
					outMessage = "署名されていないゲームデータがあります: " + f.relative;
					return false;
				}
			}

			g_entries = std::move(entries);
			g_enforced.store(true, std::memory_order_release);
			outMessage = "Content verified (" + std::to_string(g_entries.size()) + " file(s)).";
			return true;
		}
		catch (...)
		{
			outMessage = "ゲームデータの確認中にエラーが発生しました。";
			return false;
		}
	}

	bool IsEnforced() noexcept
	{
		return g_enforced.load(std::memory_order_acquire);
	}

	bool VerifyContentBytes(const std::string& pathUtf8, const void* data, std::size_t size) noexcept
	{
		if (!IsEnforced()) return true;
		try
		{
			const std::string key = NormalizeKey(pathUtf8);
			if (!IsCoveredKey(key)) return true;
			const auto it = g_entries.find(key);
			if (it == g_entries.end()) { ReportContentTamper(key, "not signed"); return false; }
			Key256 h{};
			if (!Crypto::Sha256(static_cast<const std::uint8_t*>(data), size, h) ||
				size != it->second.size || h != it->second.hash)
			{
				ReportContentTamper(key, "hash mismatch");
				return false;
			}
			return true;
		}
		catch (...) { return false; }
	}

	bool VerifyContentFile(const std::string& pathUtf8) noexcept
	{
		if (!IsEnforced()) return true;
		try
		{
			if (!IsCoveredKey(NormalizeKey(pathUtf8))) return true;
			Bytes bytes;
			const fs::path path = ProjectRoot() / Win32PathUtils::Utf8ToFsPath(
				Win32PathUtils::MakePortableProjectPathUtf8NoThrow(pathUtf8.c_str()));
			if (!ReadAllBytes(path, bytes)) return false;
			return VerifyContentBytes(pathUtf8, bytes.data(), bytes.size());
		}
		catch (...) { return false; }
	}

	bool IsCacheFileTrusted(const std::string& pathUtf8) noexcept
	{
		if (!IsEnforced()) return true;
		try
		{
			const std::string key = NormalizeKey(pathUtf8);
			if (!IsCoveredKey(key)) return false; // Data/ の外のキャッシュ（AssetCache 等）は信用しない
			const auto it = g_entries.find(key);
			if (it == g_entries.end()) return false;
			Bytes bytes;
			if (!ReadAllBytes(ProjectRoot() / Win32PathUtils::Utf8ToFsPath(key), bytes)) return false;
			Key256 h{};
			Crypto::Sha256(bytes.data(), bytes.size(), h);
			return bytes.size() == it->second.size && h == it->second.hash;
		}
		catch (...) { return false; }
	}
}
