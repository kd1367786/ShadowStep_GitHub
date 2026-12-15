#include "Pch.h"
#include "sys_EffectEmitter.h"
#include "Framework/Core/ExceptionDiagnostics.h"

#include "Scr/Common/Effect/cmp_EffectEmitter.h"
#include "Framework/Core/Logger.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Common/Effect/EffectParameterHooks.h"

namespace
{
	struct FlipbookActivityImage
	{
		int width = 0;
		int height = 0;
		std::vector<float> activity;

		float At(int x, int y) const
		{
			if (x < 0 || y < 0 || x >= width || y >= height) return 0.0f;
			return activity[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)];
		}
	};

	static bool LoadTgaActivityImage(const std::filesystem::path& path, FlipbookActivityImage& out)
	{
		std::ifstream file(path, std::ios::binary);
		if (!file) return false;

		std::array<std::uint8_t, 18> header{};
		if (!file.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size()))) return false;

		const int idLength = header[0];
		const int colorMapType = header[1];
		const int imageType = header[2];
		const int width = static_cast<int>(header[12] | (header[13] << 8));
		const int height = static_cast<int>(header[14] | (header[15] << 8));
		const int pixelDepth = header[16];
		const int descriptor = header[17];
		const int bytesPerPixel = pixelDepth / 8;

		if (colorMapType != 0 || width <= 0 || height <= 0 || width > 16384 || height > 16384) return false;
		if ((imageType != 2 && imageType != 10) || (bytesPerPixel != 3 && bytesPerPixel != 4)) return false;

		file.seekg(idLength, std::ios::cur);
		if (!file) return false;

		const size_t pixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
		std::vector<std::uint8_t> pixels(pixelCount * static_cast<size_t>(bytesPerPixel));

		if (imageType == 2)
		{
			if (!file.read(reinterpret_cast<char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()))) return false;
		}
		else
		{
			size_t dstPixel = 0;
			std::array<std::uint8_t, 4> color{};
			while (dstPixel < pixelCount && file)
			{
				std::uint8_t packet = 0;
				file.read(reinterpret_cast<char*>(&packet), 1);
				const size_t count = static_cast<size_t>((packet & 0x7fu) + 1u);
				if ((packet & 0x80u) != 0)
				{
					file.read(reinterpret_cast<char*>(color.data()), bytesPerPixel);
					for (size_t i = 0; i < count && dstPixel < pixelCount; ++i, ++dstPixel)
					{
						std::copy_n(color.data(), bytesPerPixel, pixels.data() + dstPixel * static_cast<size_t>(bytesPerPixel));
					}
				}
				else
				{
					const size_t actual = (std::min)(count, pixelCount - dstPixel);
					file.read(reinterpret_cast<char*>(pixels.data() + dstPixel * static_cast<size_t>(bytesPerPixel)),
						static_cast<std::streamsize>(actual * static_cast<size_t>(bytesPerPixel)));
					dstPixel += actual;
				}
			}
			if (dstPixel != pixelCount) return false;
		}

		out.width = width;
		out.height = height;
		out.activity.assign(pixelCount, 0.0f);
		const bool originTop = (descriptor & 0x20) != 0;
		const bool originRight = (descriptor & 0x10) != 0;

		for (int sy = 0; sy < height; ++sy)
		{
			const int y = originTop ? sy : (height - 1 - sy);
			for (int sx = 0; sx < width; ++sx)
			{
				const int x = originRight ? (width - 1 - sx) : sx;
				const size_t src = (static_cast<size_t>(sy) * static_cast<size_t>(width) + static_cast<size_t>(sx)) * static_cast<size_t>(bytesPerPixel);
				const float b = static_cast<float>(pixels[src + 0]) / 255.0f;
				const float g = static_cast<float>(pixels[src + 1]) / 255.0f;
				const float r = static_cast<float>(pixels[src + 2]) / 255.0f;
				const float luminance = (std::max)({ r, g, b });
				const float alpha = bytesPerPixel == 4 ? static_cast<float>(pixels[src + 3]) / 255.0f : luminance;
				out.activity[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] =
					bytesPerPixel == 4 ? alpha : luminance;
			}
		}
		return true;
	}

	static bool LoadTextureAlphaActivityImage(const Texture& texture, FlipbookActivityImage& out)
	{
		std::uint32_t textureWidth = 0;
		std::uint32_t textureHeight = 0;
		texture.GetSize(textureWidth, textureHeight);
		if (textureWidth == 0 || textureHeight == 0) return false;

		constexpr int kMaxAnalysisDimension = 256;
		const float scale = (std::min)(
			1.0f,
			static_cast<float>(kMaxAnalysisDimension) /
			static_cast<float>((std::max)(textureWidth, textureHeight)));
		out.width = (std::max)(1, static_cast<int>(std::ceil(static_cast<float>(textureWidth) * scale)));
		out.height = (std::max)(1, static_cast<int>(std::ceil(static_cast<float>(textureHeight) * scale)));
		out.activity.assign(static_cast<size_t>(out.width) * static_cast<size_t>(out.height), 0.0f);

		for (int y = 0; y < out.height; ++y)
		{
			const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(out.height);
			for (int x = 0; x < out.width; ++x)
			{
				const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(out.width);
				out.activity[static_cast<size_t>(y) * static_cast<size_t>(out.width) + static_cast<size_t>(x)] =
					texture.IsAlphaVisible(u, v, 8u) ? 1.0f : 0.0f;
			}
		}
		return true;
	}

	static bool TryParseExactSizeToken(const std::string& text, int& outWidth, int& outHeight)
	{
		outWidth = 0;
		outHeight = 0;
		if (text.empty()) return false;

		const std::string lower = cmp_EffectEmitter::ToLowerAscii(text);
		const size_t xPos = lower.find('x');
		if (xPos == std::string::npos || xPos == 0 || xPos + 1 >= lower.size()) return false;
		if (lower.find('x', xPos + 1) != std::string::npos) return false;

		const std::string widthText = lower.substr(0, xPos);
		const std::string heightText = lower.substr(xPos + 1);
		const auto isDigits = [](const std::string& value)
			{
				return !value.empty() && std::all_of(value.begin(), value.end(), [](unsigned char ch)
					{
						return std::isdigit(ch) != 0;
					});
			};
		if (!isDigits(widthText) || !isDigits(heightText)) return false;

		try
		{
			outWidth = std::stoi(widthText);
			outHeight = std::stoi(heightText);
		}
		catch (...)
		{
			outWidth = 0;
			outHeight = 0;
			return false;
		}
		return outWidth > 0 && outHeight > 0;
	}

	static bool TryResolveCellSizeGridFromPath(
		const std::string& path,
		std::uint32_t textureWidth,
		std::uint32_t textureHeight,
		int& outColumns,
		int& outRows)
	{
		outColumns = 0;
		outRows = 0;
		if (path.empty() || textureWidth == 0 || textureHeight == 0) return false;

		try
		{
			const std::filesystem::path fsPath = Win32PathUtils::Utf8ToFsPath(path);
			const std::filesystem::path parent = fsPath.parent_path();
			for (const auto& segment : parent)
			{
				int cellWidth = 0;
				int cellHeight = 0;
				const std::string token = Win32PathUtils::FsPathToUtf8Generic(segment);
				if (!TryParseExactSizeToken(token, cellWidth, cellHeight)) continue;
				if (cellWidth < 16 || cellHeight < 16) continue;
				if ((textureWidth % static_cast<std::uint32_t>(cellWidth)) != 0u ||
					(textureHeight % static_cast<std::uint32_t>(cellHeight)) != 0u)
				{
					continue;
				}

				const int columns = static_cast<int>(textureWidth / static_cast<std::uint32_t>(cellWidth));
				const int rows = static_cast<int>(textureHeight / static_cast<std::uint32_t>(cellHeight));
				if (columns < 1 || columns > 64 || rows < 1 || rows > 64) continue;
				if (columns * rows > 4096) continue;

				outColumns = columns;
				outRows = rows;
			}
		}
		catch (...)
		{
			outColumns = 0;
			outRows = 0;
		}

		return outColumns > 0 && outRows > 0;
	}

	static float ScoreVerticalBoundaries(const FlipbookActivityImage& image, int columns)
	{
		if (columns <= 1 || image.width < columns) return 0.0f;
		const int radius = (std::max)(1, image.width / 1024);
		double sum = 0.0;
		size_t samples = 0;
		for (int boundary = 1; boundary < columns; ++boundary)
		{
			const int x = static_cast<int>((static_cast<long long>(image.width) * boundary) / columns);
			for (int dx = -radius; dx <= radius; ++dx)
			{
				for (int y = 0; y < image.height; ++y)
				{
					sum += image.At(x + dx, y);
					++samples;
				}
			}
		}
		return samples > 0 ? static_cast<float>(sum / static_cast<double>(samples)) : 0.0f;
	}

	static float ScoreHorizontalBoundaries(const FlipbookActivityImage& image, int rows)
	{
		if (rows <= 1 || image.height < rows) return 0.0f;
		const int radius = (std::max)(1, image.height / 1024);
		double sum = 0.0;
		size_t samples = 0;
		for (int boundary = 1; boundary < rows; ++boundary)
		{
			const int y = static_cast<int>((static_cast<long long>(image.height) * boundary) / rows);
			for (int dy = -radius; dy <= radius; ++dy)
			{
				for (int x = 0; x < image.width; ++x)
				{
					sum += image.At(x, y + dy);
					++samples;
				}
			}
		}
		return samples > 0 ? static_cast<float>(sum / static_cast<double>(samples)) : 0.0f;
	}

	static int DetectAxisGrid(const FlipbookActivityImage& image, bool horizontalAxis, int hintedCount)
	{
		const int dimension = horizontalAxis ? image.width : image.height;
		const int crossDimension = horizontalAxis ? image.height : image.width;
		if (dimension <= 1 || crossDimension <= 0) return (std::max)(1, hintedCount);

		std::vector<float> profile(static_cast<size_t>(dimension), 0.0f);
		for (int p = 0; p < dimension; ++p)
		{
			double sum = 0.0;
			for (int q = 0; q < crossDimension; ++q)
			{
				sum += horizontalAxis ? image.At(p, q) : image.At(q, p);
			}
			profile[static_cast<size_t>(p)] = static_cast<float>(sum / static_cast<double>(crossDimension));
		}

		const int smoothRadius = (std::max)(1, dimension / 128);
		std::vector<float> smooth(profile.size(), 0.0f);
		for (int p = 0; p < dimension; ++p)
		{
			double sum = 0.0;
			int count = 0;
			for (int d = -smoothRadius; d <= smoothRadius; ++d)
			{
				const int sample = p + d;
				if (sample < 0 || sample >= dimension) continue;
				sum += profile[static_cast<size_t>(sample)];
				++count;
			}
			smooth[static_cast<size_t>(p)] = count > 0 ? static_cast<float>(sum / count) : 0.0f;
		}

		const float maximum = *std::max_element(smooth.begin(), smooth.end());
		if (!(maximum > 1.0e-4f)) return (std::max)(1, hintedCount);

		struct Peak { int position = 0; float value = 0.0f; };
		std::vector<Peak> candidates;
		const float threshold = maximum * 0.22f;
		for (int p = 1; p + 1 < dimension; ++p)
		{
			const float value = smooth[static_cast<size_t>(p)];
			if (value < threshold) continue;
			if (value >= smooth[static_cast<size_t>(p - 1)] && value > smooth[static_cast<size_t>(p + 1)])
			{
				candidates.push_back({ p, value });
			}
		}

		std::sort(candidates.begin(), candidates.end(), [](const Peak& a, const Peak& b)
			{
				return a.value > b.value;
			});

		const int expected = (std::clamp)(hintedCount, 1, 64);
		const int minimumDistance = (std::max)(4, dimension / ((std::max)(4, expected) * 2));
		std::vector<Peak> selected;
		for (const Peak& candidate : candidates)
		{
			bool overlaps = false;
			for (const Peak& existing : selected)
			{
				if (std::abs(existing.position - candidate.position) < minimumDistance)
				{
					overlaps = true;
					break;
				}
			}
			if (!overlaps) selected.push_back(candidate);
		}

		std::sort(selected.begin(), selected.end(), [](const Peak& a, const Peak& b)
			{
				return a.position < b.position;
			});

		if (selected.size() >= 2 && selected.size() <= 64)
		{
			double spacingSum = 0.0;
			for (size_t i = 1; i < selected.size(); ++i)
			{
				spacingSum += static_cast<double>(selected[i].position - selected[i - 1].position);
			}
			const double meanSpacing = spacingSum / static_cast<double>(selected.size() - 1);
			double deviationSum = 0.0;
			for (size_t i = 1; i < selected.size(); ++i)
			{
				deviationSum += std::fabs(static_cast<double>(selected[i].position - selected[i - 1].position) - meanSpacing);
			}
			const double relativeDeviation = meanSpacing > 1.0
				? (deviationSum / static_cast<double>(selected.size() - 1)) / meanSpacing
				: 1.0;

			if (relativeDeviation < 0.30)
			{
				return static_cast<int>(selected.size());
			}
		}

		return expected;
	}
}

namespace HRGen_sys_EffectEmitter
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_EffectEmitter);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_EffectEmitter>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}

	static bool IsPlayableEffectPath(const std::string& path)
	{
		if (!cmp_EffectEmitter::IsSupportedEffectPath(path)) return false;
		return cmp_EffectEmitter::IsEffectFileAvailable(path);
	}

	static std::filesystem::path ResolveEffectFileSystemPath(const std::string& path)
	{
		if (path.empty()) return {};

		const std::string resolved = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(path.c_str());
		if (!resolved.empty() && Win32PathUtils::FileExistsUtf8NoThrow(resolved.c_str()))
		{
			return Win32PathUtils::Utf8ToFsPath(resolved);
		}

		if (path.find('/') == std::string::npos && path.find('\\') == std::string::npos)
		{
			try
			{
				const std::filesystem::path root = Win32PathUtils::GetProjectRootPath();
				if (!root.empty())
				{
					std::error_code ec;
					const std::filesystem::path current = root / "Asset" / "Effect" / Win32PathUtils::Utf8ToFsPath(path);
					if (std::filesystem::is_regular_file(current, ec)) return current;
					ec.clear();
					const std::filesystem::path legacy = root / "Asset" / "Data" / "Effect" / Win32PathUtils::Utf8ToFsPath(path);
					if (std::filesystem::is_regular_file(legacy, ec)) return legacy;
				}
			}
			catch (...)
			{
				static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
				Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_EffectEmitter", "エフェクトのアセットパス探索（見つからない場合は空パス）");
			}
		}

		return {};
	}

	static Math::Vector3 ResolveWorldPosition(ECS::World& world, ECS::Entity entity)
	{
		if (const auto* transform = world.Get<ECS::TransformComponent>(entity))
		{
			return transform->world.Translation();
		}
		return Math::Vector3::Zero;
	}

	static void RemoveStopped(cmp_EffectEmitter::Cue& cue)
	{
		auto& manager = EffekseerManagerDX12::Instance();
		cue.activeHandles.erase(
			std::remove_if(cue.activeHandles.begin(), cue.activeHandles.end(),
				[&manager](int handle)
				{
					return handle < 0 || !manager.Exists(static_cast<Effekseer::Handle>(handle));
				}),
			cue.activeHandles.end());
	}

	static bool HasActiveInstance(const cmp_EffectEmitter::Cue& cue)
	{
		return !cue.activeHandles.empty() || !cue.activeFlipbooks.empty();
	}

	static void StopCue(cmp_EffectEmitter::Cue& cue)
	{
		auto& manager = EffekseerManagerDX12::Instance();
		for (const int handle : cue.activeHandles)
		{
			manager.Stop(static_cast<Effekseer::Handle>(handle));
		}
		cue.activeHandles.clear();
		cue.activeFlipbooks.clear();
		cue.requestStop = false;
		cue.requestPlay = false;
		cue.activeLoop = false;
	}

	static void StopAll(cmp_EffectEmitter& emitter)
	{
		for (auto& cue : emitter.cues)
		{
			StopCue(cue);
		}
		emitter.requestStopAll = false;
	}

	static void UpdateFlipbooks(cmp_EffectEmitter::Cue& cue, float dt, int frameCount)
	{
		if (cue.activeFlipbooks.empty()) return;

		const float fps = (std::max)(0.01f, cue.flipbookFps);
		const float speed = (std::max)(0.01f, cue.speed);
		const float duration = (std::max)(1.0f / fps, static_cast<float>(frameCount) / fps);
		const float advance = dt * speed;

		for (auto& instance : cue.activeFlipbooks)
		{
			instance.elapsedSeconds += advance;
			if (!std::isfinite(instance.elapsedSeconds)) instance.elapsedSeconds = 0.0f;
			if (cue.loop && duration > 0.0f && instance.elapsedSeconds >= duration)
			{
				instance.elapsedSeconds = std::fmod(instance.elapsedSeconds, duration);
			}
		}

		if (!cue.loop)
		{
			cue.activeFlipbooks.erase(
				std::remove_if(cue.activeFlipbooks.begin(), cue.activeFlipbooks.end(),
					[duration](const cmp_EffectEmitter::Cue::FlipbookInstance& instance)
					{
						return instance.elapsedSeconds >= duration;
					}),
				cue.activeFlipbooks.end());
		}
	}

	static bool PlayCue(ECS::World& world,
		ECS::Entity entity,
		cmp_EffectEmitter& emitter,
		cmp_EffectEmitter::Cue& cue,
		bool ignoreCooldown)
	{
		if (!emitter.enabled || !cue.enabled) return false;
		if (!IsPlayableEffectPath(cue.path))
		{
			Debug::Logger::Instance().Info("Effect", "Effect Cue path is not playable: %s", cue.path.c_str());
			cue.requestPlay = false;
			cue.activeLoop = false;
			return false;
		}
		if (!ignoreCooldown && cue.runtimeCooldown > 0.0f) return false;

		RemoveStopped(cue);
		if (!cue.allowOverlap && HasActiveInstance(cue))
		{
			if (cue.loop) cue.activeLoop = true;
			return false;
		}

		const Math::Vector3 position = ResolveWorldPosition(world, entity) + cue.offset;

		if (cmp_EffectEmitter::IsFlipbookEffectPath(cue.path))
		{
			cmp_EffectEmitter::Cue::FlipbookInstance instance;
			instance.elapsedSeconds = 0.0f;
			instance.spawnPosition = position;
			cue.activeFlipbooks.push_back(instance);
			cue.runtimeCooldown = (std::max)(0.0f, cue.cooldownSeconds);
			if (cue.loop) cue.activeLoop = true;
			return true;
		}

		if (!EffekseerManagerDX12::Instance().IsInitialized())
		{
			Debug::Logger::Instance().Info("Effect", "EffekseerManagerDX12 is not initialized.");
			cue.requestPlay = false;
			cue.activeLoop = false;
			return false;
		}

		const float resolvedScale = (std::max)(0.01f, cue.scale * emitter.scaleMultiplier);
		const float resolvedSpeed = (std::max)(0.01f, cue.speed);

		const Effekseer::Handle handle = EffekseerManagerDX12::Instance().Play(
			cue.path,
			position,
			resolvedScale,
			cue.rotationRad,
			resolvedSpeed);

		if (handle < 0)
		{
			Debug::Logger::Instance().Info("Effect", "Effekseer Play failed: %s", cue.path.c_str());
			cue.activeLoop = false;
			return false;
		}

		EffekseerManagerDX12::Instance().SetEffectShaderParameters(
			handle,
			cue.effectShaderMode,
			cue.effectShaderStrength,
			cue.effectShaderParam0,
			cue.effectShaderParam1,
			DirectX::SimpleMath::Vector4(
				cue.effectShaderColor.x,
				cue.effectShaderColor.y,
				cue.effectShaderColor.z,
				cue.effectShaderColor.w));

		cue.activeHandles.push_back(static_cast<int>(handle));
		cue.runtimeCooldown = (std::max)(0.0f, cue.cooldownSeconds);
		if (cue.loop) cue.activeLoop = true;
		return true;
	}

	static void UpdateActiveTransforms(ECS::World& world,
		ECS::Entity entity,
		const cmp_EffectEmitter& emitter,
		cmp_EffectEmitter::Cue& cue)
	{
		if (cue.activeHandles.empty()) return;

		auto& manager = EffekseerManagerDX12::Instance();
		const Math::Vector3 position = ResolveWorldPosition(world, entity) + cue.offset;
		const float resolvedScale = (std::max)(0.01f, cue.scale * emitter.scaleMultiplier);
		const float resolvedSpeed = (std::max)(0.01f, cue.speed);
		const DirectX::SimpleMath::Vector4 effectColor(
			cue.effectShaderColor.x,
			cue.effectShaderColor.y,
			cue.effectShaderColor.z,
			cue.effectShaderColor.w);

		for (const int handle : cue.activeHandles)
		{
			const Effekseer::Handle h = static_cast<Effekseer::Handle>(handle);
			if (cue.followEntity)
			{
				manager.SetLocation(h, position);
			}
			manager.SetRotation(h, cue.rotationRad);
			manager.SetScale(h, resolvedScale);
			manager.SetSpeed(h, resolvedSpeed);
			manager.SetEffectShaderParameters(
				h,
				cue.effectShaderMode,
				cue.effectShaderStrength,
				cue.effectShaderParam0,
				cue.effectShaderParam1,
				effectColor);
		}
	}

	static DirectX::XMMATRIX BuildFlipbookWorld(
		const cmp_EffectEmitter::Cue& cue,
		const Math::Vector3& position,
		float width,
		float height)
	{
		using namespace DirectX;

		const XMMATRIX scale = XMMatrixScaling(width, height, 1.0f);
		const XMMATRIX localRotation = XMMatrixRotationRollPitchYaw(
			cue.rotationRad.x,
			cue.rotationRad.y,
			cue.rotationRad.z);

		XMMATRIX billboard = XMMatrixIdentity();
		if (cue.flipbookBillboard)
		{
			if (const Camera* camera = Camera::GetActiveCamera())
			{
				if (cue.flipbookBillboardYAxisOnly)
				{
					const auto& cameraMatrix = camera->GetCameraMatrix();
					const float dx = cameraMatrix._41 - position.x;
					const float dz = cameraMatrix._43 - position.z;
					if (std::isfinite(dx) && std::isfinite(dz) && (std::fabs(dx) + std::fabs(dz)) > 1.0e-6f)
					{
						billboard = XMMatrixRotationY(std::atan2(dx, dz));
					}
				}
				else
				{
					// Screen-aligned full billboard. Use the active render camera basis directly
					// instead of aiming from the effect position toward Player/camera position.
					// The quad therefore stays parallel to the screen even for off-centre VFX
					// and for the overhead boss camera.
					const auto& cameraMatrix = camera->GetCameraMatrix();
					XMVECTOR right = XMVectorSet(
						cameraMatrix._11, cameraMatrix._12, cameraMatrix._13, 0.0f);
					XMVECTOR up = XMVectorSet(
						cameraMatrix._21, cameraMatrix._22, cameraMatrix._23, 0.0f);
					XMVECTOR cameraForward = XMVectorSet(
						cameraMatrix._31, cameraMatrix._32, cameraMatrix._33, 0.0f);
					if (XMVectorGetX(XMVector3LengthSq(right)) > 1.0e-8f &&
						XMVectorGetX(XMVector3LengthSq(up)) > 1.0e-8f &&
						XMVectorGetX(XMVector3LengthSq(cameraForward)) > 1.0e-8f)
					{
						right = XMVector3Normalize(right);
						up = XMVector3Normalize(up);
						// Keep the camera basis unchanged so the sprite is screen-aligned
						// without mirroring the flipbook horizontally.
						const XMVECTOR forward = XMVector3Normalize(cameraForward);
						billboard.r[0] = XMVectorSetW(right, 0.0f);
						billboard.r[1] = XMVectorSetW(up, 0.0f);
						billboard.r[2] = XMVectorSetW(forward, 0.0f);
						billboard.r[3] = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);
					}
				}
			}
		}

		return scale * localRotation * billboard * XMMatrixTranslation(position.x, position.y, position.z);
	}
}

bool ECS::sys_EffectEmitter::EnsureFlipbookQuad()
{
	if (m_flipbookQuadReady) return true;

	// Build a lightly feathered 4x4 quad instead of a hard 4-vertex rectangle.
	// Many VFX flipbook atlases (especially explosion sheets) have visible pixels
	// touching a frame cell edge. With a normal quad that becomes a hard square
	// silhouette. Vertex alpha fades only the outer ~6% of each cell and removes
	// that rectangular border without modifying the source Asset/Effect textures.
	using namespace DirectX;

	// Wider edge feather to hide rectangular sprite-card borders.
	constexpr float p[4] = { -0.50f, -0.40f, 0.40f, 0.50f };
	constexpr float u[4] = {  0.00f,  0.10f, 0.90f, 1.00f };

	std::vector<SimpleVertex> vertices;
	std::vector<uint32_t> indices;
	vertices.reserve(16);
	indices.reserve(54);

	const XMFLOAT3 normal(0.0f, 0.0f, 1.0f);
	const XMFLOAT4 tangent(1.0f, 0.0f, 0.0f, 1.0f);
	const XMUINT4 boneIndex(0, 0, 0, 0);
	const XMFLOAT4 boneWeight(0, 0, 0, 0);

	for (int y = 0; y < 4; ++y)
	{
		for (int x = 0; x < 4; ++x)
		{
			const bool edge = (x == 0 || x == 3 || y == 0 || y == 3);
			const XMFLOAT4 color(1.0f, 1.0f, 1.0f, edge ? 0.0f : 1.0f);

			// Polygon3D's normal unit quad maps the lower edge to V=1.
			vertices.push_back({
				XMFLOAT3(p[x], p[y], 0.0f),
				normal,
				color,
				XMFLOAT2(u[x], 1.0f - u[y]),
				tangent,
				boneIndex,
				boneWeight
				});
		}
	}

	for (int y = 0; y < 3; ++y)
	{
		for (int x = 0; x < 3; ++x)
		{
			const uint32_t i0 = static_cast<uint32_t>(y * 4 + x);
			const uint32_t i1 = i0 + 1;
			const uint32_t i2 = i0 + 4;
			const uint32_t i3 = i2 + 1;
			indices.push_back(i0);
			indices.push_back(i2);
			indices.push_back(i3);
			indices.push_back(i0);
			indices.push_back(i3);
			indices.push_back(i1);
		}
	}

	m_flipbookQuadReady = m_flipbookQuad.CreateCustomMesh(vertices, indices);
	return m_flipbookQuadReady;
}

ECS::sys_EffectEmitter::FlipbookGridInfo ECS::sys_EffectEmitter::ResolveFlipbookGrid(const cmp_EffectEmitter::Cue& cue)
{
	int hintedColumns = 1;
	int hintedRows = 1;
	int hintedFrames = 1;
	cmp_EffectEmitter::ResolveFlipbookGrid(cue, hintedColumns, hintedRows, hintedFrames);

	// Inspectorの明示値は最優先。片方だけ指定した場合は、もう片方にファイル名Hintを使う。
	if (cue.flipbookColumns > 0 || cue.flipbookRows > 0)
	{
		FlipbookGridInfo manual;
		manual.columns = hintedColumns;
		manual.rows = hintedRows;
		manual.frameCount = cue.flipbookFrameCount > 0
			? (std::clamp)(cue.flipbookFrameCount, 1, manual.columns * manual.rows)
			: manual.columns * manual.rows;
		if (auto texture = ResolveFlipbookTexture(cue.path))
		{
			texture->GetSize(manual.textureWidth, manual.textureHeight);
		}
		return manual;
	}

	const auto cached = m_flipbookGridCache.find(cue.path);
	if (cached != m_flipbookGridCache.end())
	{
		FlipbookGridInfo result = cached->second;
		result.frameCount = cue.flipbookFrameCount > 0
			? (std::clamp)(cue.flipbookFrameCount, 1, result.columns * result.rows)
			: result.columns * result.rows;
		return result;
	}

	FlipbookGridInfo result;
	std::shared_ptr<Texture> texture = ResolveFlipbookTexture(cue.path);
	if (texture)
	{
		texture->GetSize(result.textureWidth, result.textureHeight);
	}

	// Some Brackeys bundle explosion sheets are named *_8x8.tga, but the actual
	// image content is five 204.8px cells across and five rows (25 frames).
	// Verified from transparent gaps in the 1024x1024 atlas. Treat those known
	// explosion sheets as 5x5 before applying filename hints. Fire/smoke sheets
	// whose content really is 8x8 still use their filename hint normally.
	int pathColumns = 0;
	int pathRows = 0;
	const std::string lowerPath = cmp_EffectEmitter::ToLowerAscii(cue.path);
	const bool brackeysExplosion5x5 =
		lowerPath.find("explosion_01_8x8.tga") != std::string::npos ||
		lowerPath.find("explosion_02_8x8.tga") != std::string::npos ||
		lowerPath.find("explosion_smoke_01_8x8.tga") != std::string::npos;
	if (brackeysExplosion5x5)
	{
		result.columns = 5;
		result.rows = 5;
	}
	else if (cmp_EffectEmitter::TryParseFlipbookGridFromPath(cue.path, pathColumns, pathRows))
	{
		result.columns = pathColumns;
		result.rows = pathRows;
	}
	else if (TryResolveCellSizeGridFromPath(
		cue.path,
		result.textureWidth,
		result.textureHeight,
		pathColumns,
		pathRows))
	{
		// Pipoya等の「192x192」「480x480」Folderは1セルのサイズとして解釈する。
		result.columns = pathColumns;
		result.rows = pathRows;
	}
	else
	{
		FlipbookActivityImage image;
		bool activityLoaded = false;

		const std::string ext = cmp_EffectEmitter::ToLowerAscii(
			std::filesystem::path(cue.path).extension().string());
		if (ext == ".tga")
		{
			const std::filesystem::path resolved = HRGen_sys_EffectEmitter::ResolveEffectFileSystemPath(cue.path);
			activityLoaded = !resolved.empty() && LoadTgaActivityImage(resolved, image);
			if (activityLoaded && (result.textureWidth == 0 || result.textureHeight == 0))
			{
				result.textureWidth = static_cast<std::uint32_t>(image.width);
				result.textureHeight = static_cast<std::uint32_t>(image.height);
			}
		}
		else if (texture)
		{
			// PNGはTexture読み込み時に作られるCPU Alpha Maskを使う。
			// 画像を分割ファイルへ書き出さず、透明領域の周期だけを低解像度で解析する。
			activityLoaded = LoadTextureAlphaActivityImage(*texture, image);
		}

		if (activityLoaded)
		{
			result.columns = DetectAxisGrid(image, true, 1);
			result.rows = DetectAxisGrid(image, false, 1);
		}
		else
		{
			result.columns = 1;
			result.rows = 1;
		}
	}

	result.columns = (std::clamp)(result.columns, 1, 256);
	result.rows = (std::clamp)(result.rows, 1, 256);
	result.frameCount = result.columns * result.rows;
	m_flipbookGridCache[cue.path] = result;

	if (cue.flipbookFrameCount > 0)
	{
		result.frameCount = (std::clamp)(cue.flipbookFrameCount, 1, result.columns * result.rows);
	}
	return result;
}

void ECS::sys_EffectEmitter::Warmup(ECS::World& world)
{
	world.ViewAll<cmp_EffectEmitter>([&](ECS::Entity, cmp_EffectEmitter& emitter)
		{
			for (const auto& cue : emitter.cues)
			{
				if (cue.path.empty()) continue;
				if (cmp_EffectEmitter::IsFlipbookEffectPath(cue.path))
				{
					ResolveFlipbookTexture(cue.path);
					ResolveFlipbookGrid(cue);
					ResolveAutoAlphaFromLuminance(cue.path);
				}
				else if (EffekseerManagerDX12::Instance().IsInitialized())
				{
					EffekseerManagerDX12::Instance().Preload(cue.path);
				}
			}
		});
}

std::shared_ptr<Texture> ECS::sys_EffectEmitter::ResolveFlipbookTexture(const std::string& path)
{
	const auto found = m_flipbookTextureCache.find(path);
	if (found != m_flipbookTextureCache.end())
	{
		if (auto texture = found->second.lock()) return texture;
	}

	const std::filesystem::path resolved = HRGen_sys_EffectEmitter::ResolveEffectFileSystemPath(path);
	if (resolved.empty()) return nullptr;

	auto texture = AssetsDX12::Instance().LoadTexture(resolved);
	if (texture) m_flipbookTextureCache[path] = texture;
	return texture;
}

bool ECS::sys_EffectEmitter::ResolveAutoAlphaFromLuminance(const std::string& path)
{
	const auto found = m_autoAlphaFromLuminanceCache.find(path);
	if (found != m_autoAlphaFromLuminanceCache.end()) return found->second;

	bool useLuminance = false;
	const std::string ext = cmp_EffectEmitter::ToLowerAscii(
		std::filesystem::path(path).extension().string());

	// PNGはWICでAlphaを保持してTexture化されるため、AutoではTexture Alphaを使う。
	// TGAだけ24-bit RGBかをHeaderで判定し、Alphaが無い場合にRGB輝度Alphaへ切り替える。
	if (ext == ".tga")
	{
		const std::filesystem::path resolved = HRGen_sys_EffectEmitter::ResolveEffectFileSystemPath(path);
		if (!resolved.empty())
		{
			std::ifstream file(resolved, std::ios::binary);
			std::array<std::uint8_t, 18> header{};
			if (file.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size())))
			{
				const int imageType = header[2];
				const int pixelDepth = header[16];
				if ((imageType == 2 || imageType == 10) && (pixelDepth == 24 || pixelDepth == 32))
				{
					useLuminance = pixelDepth < 32;
				}
			}
		}
	}

	m_autoAlphaFromLuminanceCache[path] = useLuminance;
	return useLuminance;
}

void ECS::sys_EffectEmitter::Update(ECS::World& world, float dt)
{
	if (dt < 0.0f) dt = 0.0f;

	// 読み込み中（遷移の幕の裏）に、フリップブックの画像と分割数を先に読んでおく。
	// ここで読まないと、ステージが見え始めた最初のフレームで数MBのTGAを読み、開始演出がカクつく。
	if (world.IsInitializationPass()) Warmup(world);

	world.View<cmp_EffectEmitter>([&](ECS::Entity entity, cmp_EffectEmitter& emitter)
		{
			if (emitter.requestStopAll)
			{
				HRGen_sys_EffectEmitter::StopAll(emitter);
			}

			for (auto& cue : emitter.cues)
			{
				if (cue.runtimeCooldown > 0.0f)
				{
					cue.runtimeCooldown -= dt;
					if (cue.runtimeCooldown < 0.0f) cue.runtimeCooldown = 0.0f;
				}

				HRGen_sys_EffectEmitter::RemoveStopped(cue);
				HRGen_sys_EffectEmitter::UpdateActiveTransforms(world, entity, emitter, cue);
				int activeFrameCount = 1;
				if (cmp_EffectEmitter::IsFlipbookEffectPath(cue.path))
				{
					activeFrameCount = ResolveFlipbookGrid(cue).frameCount;
				}
				HRGen_sys_EffectEmitter::UpdateFlipbooks(cue, dt, activeFrameCount);

				if (cue.requestStop)
				{
					HRGen_sys_EffectEmitter::StopCue(cue);
					continue;
				}

				if (cue.requestPlay)
				{
					cue.requestPlay = false;
					HRGen_sys_EffectEmitter::PlayCue(world, entity, emitter, cue, false);
				}

				if (cue.loop && cue.activeLoop && cue.enabled && emitter.enabled && !HRGen_sys_EffectEmitter::HasActiveInstance(cue))
				{
					HRGen_sys_EffectEmitter::PlayCue(world, entity, emitter, cue, true);
				}
			}
		});
}

DrawPhase3D ECS::sys_EffectEmitter::CollectActiveDrawPhases(ECS::World& world)
{
	DrawPhase3D phases = DrawPhase3D::None;
	world.View<cmp_EffectEmitter>([&](ECS::Entity, cmp_EffectEmitter& emitter)
		{
			if (!emitter.enabled) return;
			for (const auto& cue : emitter.cues)
			{
				if (cue.enabled &&
					cmp_EffectEmitter::IsFlipbookEffectPath(cue.path) &&
					cmp_EffectEmitter::ResolveFlipbookRenderSpace(cue) == cmp_EffectEmitter::FlipbookRenderSpace::World3D &&
					!cue.activeFlipbooks.empty())
				{
					phases |= DrawPhase3D::Unlit;
					return;
				}
			}
		});
	return phases;
}

void ECS::sys_EffectEmitter::Draw(ECS::World& world)
{
	const DrawPhase3D pass = world.GetCurrentDrawPass();
	if ((pass & DrawPhase3D::Unlit) == DrawPhase3D::None) return;

	auto& shader = ShaderManager::Instance().Standard();
	if (shader.IsVelocityPass()) return;
	if (!EnsureFlipbookQuad()) return;

	world.View<cmp_EffectEmitter>([&](ECS::Entity entity, cmp_EffectEmitter& emitter)
		{
			if (!emitter.enabled) return;

			for (auto& cue : emitter.cues)
			{
				if (!cue.enabled ||
					!cmp_EffectEmitter::IsFlipbookEffectPath(cue.path) ||
					cmp_EffectEmitter::ResolveFlipbookRenderSpace(cue) != cmp_EffectEmitter::FlipbookRenderSpace::World3D ||
					cue.activeFlipbooks.empty())
				{
					continue;
				}

				std::shared_ptr<Texture> texture = ResolveFlipbookTexture(cue.path);
				if (!texture) continue;

				const FlipbookGridInfo grid = ResolveFlipbookGrid(cue);
				const int columns = grid.columns;
				const int rows = grid.rows;
				const int frameCount = grid.frameCount;

				std::uint32_t textureWidth = grid.textureWidth;
				std::uint32_t textureHeight = grid.textureHeight;
				if (textureWidth == 0 || textureHeight == 0) texture->GetSize(textureWidth, textureHeight);

				const float uvWidth = 1.0f / static_cast<float>(columns);
				const float uvHeight = 1.0f / static_cast<float>(rows);
				const float cellPixelWidth = textureWidth > 0
					? static_cast<float>(textureWidth) / static_cast<float>(columns) : 0.0f;
				const float cellPixelHeight = textureHeight > 0
					? static_cast<float>(textureHeight) / static_cast<float>(rows) : 0.0f;
				const float insetPixelsU = std::clamp(cellPixelWidth * 0.015f, 1.5f, 3.0f);
				const float insetPixelsV = std::clamp(cellPixelHeight * 0.015f, 1.5f, 3.0f);
				const float insetU = textureWidth > 0 ? insetPixelsU / static_cast<float>(textureWidth) : 0.0f;
				const float insetV = textureHeight > 0 ? insetPixelsV / static_cast<float>(textureHeight) : 0.0f;
				const DirectX::XMFLOAT2 uvScale(
					(std::max)(1.0e-6f, uvWidth - insetU * 2.0f),
					(std::max)(1.0e-6f, uvHeight - insetV * 2.0f));
				const float fps = (std::max)(0.01f, cue.flipbookFps);
				const float resolvedScale = (std::max)(0.01f, cue.scale * emitter.scaleMultiplier);

				float aspect = 1.0f;
				if (cue.flipbookPreserveAspect && textureWidth > 0 && textureHeight > 0)
				{
					const float cellWidth = static_cast<float>(textureWidth) / static_cast<float>(columns);
					const float cellHeight = static_cast<float>(textureHeight) / static_cast<float>(rows);
					if (cellHeight > 1.0e-6f) aspect = (std::clamp)(cellWidth / cellHeight, 0.01f, 100.0f);
				}

				bool alphaFromLuminance = false;
				if (cue.flipbookAlphaMode == 2) alphaFromLuminance = true;
				else if (cue.flipbookAlphaMode == 0) alphaFromLuminance = ResolveAutoAlphaFromLuminance(cue.path);

				m_flipbookQuad.SetExternalTexture(texture.get());
				const Math::Vector3 followPosition = HRGen_sys_EffectEmitter::ResolveWorldPosition(world, entity) + cue.offset;

				for (const auto& instance : cue.activeFlipbooks)
				{
					int frame = static_cast<int>(std::floor(instance.elapsedSeconds * fps));
					frame = (std::clamp)(frame, 0, frameCount - 1);
					if (cue.flipbookReverse) frame = frameCount - 1 - frame;

					const int column = frame % columns;
					const int row = frame / columns;
					const DirectX::XMFLOAT2 uvOffset(
						static_cast<float>(column) * uvWidth + insetU,
						static_cast<float>(row) * uvHeight + insetV);

					const Math::Vector3 position = cue.followEntity ? followPosition : instance.spawnPosition;
					const float width = resolvedScale * aspect;
					const float height = resolvedScale;
					const DirectX::XMMATRIX worldMatrix = HRGen_sys_EffectEmitter::BuildFlipbookWorld(cue, position, width, height);

					shader.DrawVfxFlipbook(
						m_flipbookQuad,
						worldMatrix,
						DirectX::XMFLOAT4(
							cue.flipbookColor.x,
							cue.flipbookColor.y,
							cue.flipbookColor.z,
							cue.flipbookColor.w),
						uvScale,
						uvOffset,
						alphaFromLuminance,
						cue.effectShaderMode,
						cue.effectShaderStrength,
						cue.effectShaderParam0,
						cue.effectShaderParam1,
						DirectX::XMFLOAT4(
							cue.effectShaderColor.x,
							cue.effectShaderColor.y,
							cue.effectShaderColor.z,
							cue.effectShaderColor.w));
				}
			}
		});
}

void ECS::sys_EffectEmitter::DrawSprite2D(ECS::World& world)
{
	auto& sprite = ShaderManager::Instance().Sprite2D();
	// 画面空間エフェクトのフェード係数。ゲームの演出状態（開始演出・ポーズ等）に応じた値は
	// ゲーム側が EffectParameterHooks に登録する。登録が無ければ 1。
	const float presentationAlpha = EffectParameterHooks::ResolveScreenFxAlpha(&world);
	if (presentationAlpha <= 0.002f) return;

	world.View<cmp_EffectEmitter>([&](ECS::Entity entity, cmp_EffectEmitter& emitter)
		{
			if (!emitter.enabled) return;

			for (auto& cue : emitter.cues)
			{
				if (!cue.enabled ||
					!cmp_EffectEmitter::IsFlipbookEffectPath(cue.path) ||
					cmp_EffectEmitter::ResolveFlipbookRenderSpace(cue) != cmp_EffectEmitter::FlipbookRenderSpace::Screen2D ||
					cue.activeFlipbooks.empty())
				{
					continue;
				}

				std::shared_ptr<Texture> texture = ResolveFlipbookTexture(cue.path);
				if (!texture) continue;

				const FlipbookGridInfo grid = ResolveFlipbookGrid(cue);
				const int columns = grid.columns;
				const int rows = grid.rows;
				const int frameCount = grid.frameCount;

				std::uint32_t textureWidth = grid.textureWidth;
				std::uint32_t textureHeight = grid.textureHeight;
				if (textureWidth == 0 || textureHeight == 0)
				{
					texture->GetSize(textureWidth, textureHeight);
				}
				if (textureWidth == 0 || textureHeight == 0) continue;

				const float uvWidth = 1.0f / static_cast<float>(columns);
				const float uvHeight = 1.0f / static_cast<float>(rows);
				const float cellPixelWidth = static_cast<float>(textureWidth) / static_cast<float>(columns);
				const float cellPixelHeight = static_cast<float>(textureHeight) / static_cast<float>(rows);
				const float insetPixelsU = std::clamp(cellPixelWidth * 0.015f, 1.5f, 3.0f);
				const float insetPixelsV = std::clamp(cellPixelHeight * 0.015f, 1.5f, 3.0f);
				const float insetU = insetPixelsU / static_cast<float>(textureWidth);
				const float insetV = insetPixelsV / static_cast<float>(textureHeight);
				const float fps = (std::max)(0.01f, cue.flipbookFps);
				const float resolvedScale = (std::max)(0.01f, cue.scale * emitter.scaleMultiplier);

				const float cellWidth = static_cast<float>(textureWidth) / static_cast<float>(columns);
				const float cellHeight = static_cast<float>(textureHeight) / static_cast<float>(rows);
				const float width = cue.flipbookPreserveAspect
					? cellWidth * resolvedScale
					: cellHeight * resolvedScale;
				const float height = cellHeight * resolvedScale;
				if (!(width > 0.0f) || !(height > 0.0f) || !std::isfinite(width) || !std::isfinite(height)) continue;

				bool alphaFromLuminance = false;
				if (cue.flipbookAlphaMode == 2) alphaFromLuminance = true;
				else if (cue.flipbookAlphaMode == 0) alphaFromLuminance = ResolveAutoAlphaFromLuminance(cue.path);

				const Math::Vector3 followPosition =
					HRGen_sys_EffectEmitter::ResolveWorldPosition(world, entity) + cue.offset;
				const DirectX::XMFLOAT4 color(
					cue.flipbookColor.x,
					cue.flipbookColor.y,
					cue.flipbookColor.z,
					cue.flipbookColor.w * presentationAlpha);
				const DirectX::XMFLOAT4 effectColor(
					cue.effectShaderColor.x,
					cue.effectShaderColor.y,
					cue.effectShaderColor.z,
					cue.effectShaderColor.w);
				const DirectX::XMFLOAT4 rect(0.0f, 0.0f, width, height);

				for (const auto& instance : cue.activeFlipbooks)
				{
					int frame = static_cast<int>(std::floor(instance.elapsedSeconds * fps));
					frame = (std::clamp)(frame, 0, frameCount - 1);
					if (cue.flipbookReverse) frame = frameCount - 1 - frame;

					const int column = frame % columns;
					const int row = frame / columns;
					const float u0 = static_cast<float>(column) * uvWidth + insetU;
					const float v0 = static_cast<float>(row) * uvHeight + insetV;
					const float u1 = static_cast<float>(column + 1) * uvWidth - insetU;
					const float v1 = static_cast<float>(row + 1) * uvHeight - insetV;
					const DirectX::XMFLOAT4 uvRect(u0, v0, u1, v1);

					const Math::Vector3 position = cue.followEntity ? followPosition : instance.spawnPosition;
					const DirectX::XMMATRIX worldMatrix =
						DirectX::XMMatrixRotationZ(cue.rotationRad.z) *
						DirectX::XMMatrixTranslation(position.x, position.y, 0.0f);

					sprite.DrawRegionVfx(
						*texture,
						&rect,
						&uvRect,
						&color,
						worldMatrix,
						alphaFromLuminance,
						cue.effectShaderMode,
						cue.effectShaderStrength,
						cue.effectShaderParam0,
						cue.effectShaderParam1,
						effectColor);
				}
			}
		});
}

void Register_sys_EffectEmitter(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// NodeGraphExecutorが出した再生リクエストをECS更新内で処理する。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_EffectEmitter, 968, &HRGen_sys_EffectEmitter::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_EffectEmitter, &HRGen_sys_EffectEmitter::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_EffectEmitter::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_EffectEmitter::kTypeKey);
		host.Log(message.c_str());
	}
}
