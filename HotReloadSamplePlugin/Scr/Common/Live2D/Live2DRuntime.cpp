#include "Pch.h"
#include "Scr/Common/Live2D/Live2DRuntime.h"

#include <fstream>
#include <malloc.h>

#include <CubismFramework.hpp>
#include <ICubismAllocator.hpp>
#include <Rendering/CubismRenderer.hpp>

#include "Framework/Core/Logger.h"
#include "Framework/Platform/Win32PathUtils.h"

namespace
{
	class Allocator final : public Csm::ICubismAllocator
	{
	public:
		void* Allocate(const Csm::csmSizeType size) override { return std::malloc(size); }
		void Deallocate(void* memory) override { std::free(memory); }
		void* AllocateAligned(const Csm::csmSizeType size, const Csm::csmUint32 alignment) override { return _aligned_malloc(size, alignment); }
		void DeallocateAligned(void* alignedMemory) override { _aligned_free(alignedMemory); }
	};

	void LogFromCubism(const char* message)
	{
		if (!message) return;
		std::string text(message);
		while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
		Debug::Logger::Instance().Info("Live2D", "%s", text.c_str());
	}

	// Framework が自分でファイルを読む時に使う（今の使い方では呼ばれないが、空だと呼ばれた時に落ちるので用意する）。
	Csm::csmByte* LoadFileForCubism(const std::string filePath, Csm::csmSizeInt* outSize)
	{
		std::vector<uint8_t> bytes;
		if (!HRLive2D::ReadFileBytes(filePath, bytes) || bytes.empty())
		{
			if (outSize) *outSize = 0;
			return nullptr;
		}
		auto* out = new Csm::csmByte[bytes.size()];
		std::memcpy(out, bytes.data(), bytes.size());
		if (outSize) *outSize = static_cast<Csm::csmSizeInt>(bytes.size());
		return out;
	}
	void ReleaseBytesForCubism(Csm::csmByte* bytes) { delete[] bytes; }

	Allocator g_allocator;
	Csm::CubismFramework::Option g_option{};
	bool g_started = false;
}

// 公式の描画部分は組み込まないので、Framework が参照する生成・後始末だけを空で用意する。
// 描画は HRLive2D::Renderer がモデルから直接メッシュを読んで行う。
namespace Live2D { namespace Cubism { namespace Framework { namespace Rendering {
	CubismRenderer* CubismRenderer::Create(csmUint32, csmUint32) { return nullptr; }
	void CubismRenderer::StaticRelease() {}
}}}}

namespace HRLive2D
{
	bool EnsureFramework()
	{
		if (g_started) return Csm::CubismFramework::IsInitialized();
		g_started = true;
		g_option.LogFunction = &LogFromCubism;
		g_option.LoggingLevel = Csm::CubismFramework::Option::LogLevel_Warning;
		g_option.LoadFileFunction = &LoadFileForCubism;
		g_option.ReleaseBytesFunction = &ReleaseBytesForCubism;
		if (!Csm::CubismFramework::StartUp(&g_allocator, &g_option))
		{
			Debug::Logger::Instance().Error("Live2D", "CubismFramework::StartUp failed");
			return false;
		}
		Csm::CubismFramework::Initialize();
		return Csm::CubismFramework::IsInitialized();
	}

	bool ReadFileBytes(const std::string& pathUtf8, std::vector<uint8_t>& out)
	{
		out.clear();
		std::ifstream ifs(Win32PathUtils::Utf8ToFsPath(pathUtf8), std::ios::binary | std::ios::ate);
		if (!ifs) return false;
		const std::streamsize size = ifs.tellg();
		if (size <= 0) return false;
		out.resize(static_cast<size_t>(size));
		ifs.seekg(0, std::ios::beg);
		return static_cast<bool>(ifs.read(reinterpret_cast<char*>(out.data()), size));
	}
}
