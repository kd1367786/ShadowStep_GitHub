#include "Pch.h"
#include "Framework/Runtime/RuntimeFontManager.h"

#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Asset/AssetMeta.h"

namespace
{
	constexpr int kRuntimeFontMinBakeSize = 128;
	constexpr int kRuntimeFontMaxBakeSize = 512;
	constexpr std::uint32_t kRuntimeFontBinaryCacheVersion = 1u;
	constexpr std::uint64_t kMaxRuntimeFontBytes = 256ull * 1024ull * 1024ull;

	bool IsPathInsideProject(const std::filesystem::path& source)
	{
		std::error_code ec;
		auto absSource = std::filesystem::absolute(source, ec);
		if (ec) return false;
		const auto root = Win32PathUtils::GetProjectRootPath();
		if (root.empty()) return false;
		ec.clear();
		auto relative = std::filesystem::relative(absSource, root, ec);
		if (ec || relative.empty()) return false;
		for (const auto& part : relative)
		{
			if (part == "..") return false;
		}
		return true;
	}

	std::shared_ptr<std::vector<unsigned char>> ReadFontBytes(const std::filesystem::path& path)
	{
		std::error_code ec;
		const auto size = std::filesystem::file_size(path, ec);
		if (ec || size == 0 || size > kMaxRuntimeFontBytes ||
			size > static_cast<std::uintmax_t>((std::numeric_limits<int>::max)())) return {};
		auto bytes = std::make_shared<std::vector<unsigned char>>(static_cast<std::size_t>(size));
		std::ifstream in(path, std::ios::binary);
		if (!in) return {};
		in.read(reinterpret_cast<char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
		if (!in || static_cast<std::size_t>(in.gcount()) != bytes->size()) return {};
		return bytes;
	}

	std::shared_ptr<std::vector<unsigned char>> LoadPersistentFontBytes(const std::string& resolvedUtf8)
	{
		const std::filesystem::path source = Win32PathUtils::Utf8ToFsPath(resolvedUtf8);
		if (source.empty()) return {};

		// Windows system fonts and other external files are readable but usually not writable
		// for a sidecar. Only project assets get persistent GUID metadata.
		if (!IsPathInsideProject(source)) return ReadFontBytes(source);

		auto lookup = AssetMeta::EnsureSourceCopyCache(
			source, AssetMeta::AssetType::Font, "font-binary",
			kRuntimeFontBinaryCacheVersion,
			std::filesystem::path("AssetCache") / "FontCache",
			".fontbin", "runtime");

		if (lookup.valid)
		{
			if (auto cached = ReadFontBytes(lookup.cachePath)) return cached;
		}
		return ReadFontBytes(source);
	}

	const ImWchar* GetRuntimeFullJapaneseGlyphRanges()
	{
		static ImVector<ImWchar> ranges;
		if (!ranges.empty())
		{
			return ranges.Data;
		}

		ImFontGlyphRangesBuilder builder;
		builder.AddRanges(ImGui::GetIO().Fonts->GetGlyphRangesDefault());
		builder.AddRanges(ImGui::GetIO().Fonts->GetGlyphRangesJapanese());
		// Runtime文字列もEntity名や説明文に常用外漢字が混じるため、
		// CJK Unified Ideographsまで許可する。実際にBakeするのは表示した文字だけなので、
		// Editor初期化時のように全グリフを先読みしない。
		static const ImWchar cjkRanges[] =
		{
			0x2000, 0x206F,
			0x3000, 0x30FF,
			0x31F0, 0x31FF,
			0x4E00, 0x9FFF,
			0xFF00, 0xFFEF,
			0,
		};
		builder.AddRanges(cjkRanges);
		builder.AddChar(0xFFFD);
		builder.BuildRanges(&ranges);
		return ranges.Data;
	}
	ImFont* GetDefaultRuntimeFont()
	{
		if (!ImGui::GetCurrentContext()) return nullptr;
		ImGuiIO& io = ImGui::GetIO();
		if (io.FontDefault) return io.FontDefault;
		if (io.Fonts && io.Fonts->Fonts.Size > 0) return io.Fonts->Fonts[0];
		return nullptr;
	}

}

RuntimeFontManager& RuntimeFontManager::Instance()
{
	static RuntimeFontManager inst;
	return inst;
}

int RuntimeFontManager::RoundRuntimeBakeSize(float requestedPixelSize)
{
	if (!std::isfinite(requestedPixelSize) || requestedPixelSize <= 1.0f)
	{
		return kRuntimeFontMinBakeSize;
	}

	const int desired = std::clamp(
		static_cast<int>(std::ceil(requestedPixelSize)),
		1,
		kRuntimeFontMaxBakeSize);

	// 小さい文字は小さい Bake を使う。128px の字を 20px 前後まで縮めると、ミップが無いため
	// 線がつぶれてガタガタに見える。サイズを指定しない呼び出し（<= 1）は従来どおり 128px。
	if (desired <= 32) return 32;
	if (desired <= 48) return 48;
	if (desired <= 64) return 64;
	if (desired <= 96) return 96;
	if (desired <= 128) return 128;
	if (desired <= 192) return 192;
	if (desired <= 256) return 256;
	if (desired <= 384) return 384;
	return 512;
}

float RuntimeFontManager::GetRuntimeBakeSize(float requestedPixelSize)
{
	return static_cast<float>(RoundRuntimeBakeSize(requestedPixelSize));
}

std::string RuntimeFontManager::MakeKey(const std::string& resolvedPath, int roundedSize)
{
	return resolvedPath + "#" + std::to_string(roundedSize);
}

std::string RuntimeFontManager::ResolvePath(const std::string& pathUtf8)
{
	if (pathUtf8.empty()) return std::string();
	std::string resolved = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(pathUtf8.c_str());
	if (resolved.empty()) resolved = pathUtf8;
	return resolved;
}

ImFont* RuntimeFontManager::RequestFont(const std::string& pathUtf8, float fontSize, bool* outFailed)
{
	if (outFailed) *outFailed = false;
	if (!ImGui::GetCurrentContext()) return nullptr;
	if (pathUtf8.empty()) return GetDefaultRuntimeFont();

	const std::string resolved = ResolvePath(pathUtf8);
	const int roundedSize = RoundRuntimeBakeSize(fontSize);
	const std::string key = MakeKey(resolved, roundedSize);

	{
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_fonts.find(key);
		if (it != m_fonts.end())
		{
			if (outFailed) *outFailed = it->second.failed;
			return it->second.font ? it->second.font : GetDefaultRuntimeFont();
		}

		m_pending.emplace(key, std::make_pair(resolved, roundedSize));
	}

	return GetDefaultRuntimeFont();
}

void RuntimeFontManager::ProcessPendingBeforeNewFrame()
{
	if (!ImGui::GetCurrentContext()) return;

	std::unordered_map<std::string, std::pair<std::string, int>> pending;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		pending.swap(m_pending);
	}
	if (pending.empty()) return;

	ImGuiIO& io = ImGui::GetIO();
	const ImWchar* ranges = GetRuntimeFullJapaneseGlyphRanges();

	for (const auto& kv : pending)
	{
		const std::string& key = kv.first;
		const std::string& resolved = kv.second.first;
		const int size = kv.second.second;

		FontEntry entry{};
		if (!resolved.empty() && Win32PathUtils::FileExistsUtf8NoThrow(resolved.c_str()))
		{
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				auto it = m_fontSources.find(resolved);
				if (it != m_fontSources.end()) entry.sourceBytes = it->second;
			}
			if (!entry.sourceBytes)
			{
				auto loadedBytes = LoadPersistentFontBytes(resolved);
				if (loadedBytes)
				{
					std::lock_guard<std::mutex> lock(m_mutex);
					auto& sharedBytes = m_fontSources[resolved];
					if (!sharedBytes) sharedBytes = std::move(loadedBytes);
					entry.sourceBytes = sharedBytes;
				}
			}
			if (entry.sourceBytes && !entry.sourceBytes->empty() &&
				entry.sourceBytes->size() <= static_cast<std::size_t>((std::numeric_limits<int>::max)()))
			{
				ImFontConfig config{};
				config.FontDataOwnedByAtlas = false;
				entry.font = io.Fonts->AddFontFromMemoryTTF(
					entry.sourceBytes->data(), static_cast<int>(entry.sourceBytes->size()),
					static_cast<float>(size), &config, ranges);
				if (entry.font && io.Fonts->Builder)
				{
					// ImGui 1.92+ はAddText(font, fontSize)のfontSizeごと(整数px単位)に別Bakeを作る。
					// 拡大縮小アニメする文字だと毎フレーム新サイズのBake→FontAtlas再作成/全面Upload→GPU待ちが走り、
					// FPS急落やUpload Buffer確保失敗(ImGui_ImplDX12_UpdateTexture assert)になる。
					// このFontはsize専用なので、そのサイズだけをBakeして固定し、描画時はスケールさせる。
					entry.font->GetFontBaked(static_cast<float>(size));
					entry.font->Flags |= ImFontFlags_LockBakedSizes;
				}
			}
		}
		entry.failed = (entry.font == nullptr);

		std::lock_guard<std::mutex> lock(m_mutex);
		m_fonts[key] = entry;
	}
}

void RuntimeFontManager::Clear()
{
	std::lock_guard<std::mutex> lock(m_mutex);
	m_fonts.clear();
	m_pending.clear();
	m_fontSources.clear();
}

int RuntimeFontManager::GetCachedFontCount() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return static_cast<int>(m_fonts.size());
}

int RuntimeFontManager::GetPendingFontCount() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return static_cast<int>(m_pending.size());
}
