#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <DirectXMath.h>
#include <magic_enum.hpp>

#include "Framework/Core/AssetsDX12.h"
#include "Framework/Core/StringUtil.h"
#include "Framework/Graphics/Geometry/Polygon.h"
#include "Framework/Graphics/Resources/Texture.h"
#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Shader/ShaderPhase.h"
#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// 画像を3D空間上の任意ポリゴンへ貼って描画するコンポーネント。
	// obj_Polygon と同じ Polygon3D + StandardShader::DrawPolygon 経路で描く。
	struct cmp_Polygon3DRenderer final : public IComponent
	{
		struct Vertex3D
		{
			DirectX::XMFLOAT3 position{ 0.0f, 0.0f, 0.0f };
			DirectX::XMFLOAT2 uv{ 0.0f, 0.0f };
		};

		bool enabled = true;
		DirectX::XMFLOAT4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
		DrawPhase3D drawPhase = DrawPhase3D::Unlit;

		// ONなら裏面用の三角形も追加する。画像板を裏から見ても消えにくくしたい時に使う。
		bool doubleSided = false;

		// ONなら頂点座標のAABBからUVを自動計算する。OFFなら各頂点のUVを直接使う。
		bool autoUvFromBounds = true;
		bool showVertexEditor = true;

		std::string texturePath;
		std::shared_ptr<Texture> texture{};
		bool m_editorLastTextureLoadFailed = false;

		std::vector<Vertex3D> vertices;

		// Runtime/editor cache。保存しない。
		Polygon3D polygon;
		bool meshDirty = true;
		bool textureDirty = false;

		cmp_Polygon3DRenderer()
		{
			ResetToQuad(1.0f, 1.0f);
		}

		bool HasPhase(DrawPhase3D phase) const
		{
			return (drawPhase & phase) != DrawPhase3D::None;
		}

		static std::string NormalizeSlashes(std::string s)
		{
			return StringUtil::NormalizeSlashesCopy(s);
		}

		static bool IsSupportedTexturePath(const std::string& p)
		{
			std::string s = StringUtil::ToLowerAsciiCopy(NormalizeSlashes(p));
			const size_t dot = s.find_last_of('.');
			if (dot == std::string::npos) return false;
			const std::string ext = s.substr(dot);
			return (ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
				ext == ".bmp" || ext == ".tga" || ext == ".dds" ||
				ext == ".tif" || ext == ".tiff");
		}

		static bool OpenTextureFileDialog(std::string& filepath)
		{
			return Win32FileDialog::OpenTextureFileDialog(nullptr, filepath);
		}

		bool LoadTextureFromPath(const std::string& inPath)
		{
			try
			{
				const std::string normalized = NormalizeSlashes(inPath);
				if (!IsSupportedTexturePath(normalized))
				{
					m_editorLastTextureLoadFailed = true;
					texture.reset();
					polygon.SetExternalTexture(nullptr);
					return false;
				}

				auto tex = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(normalized));
				if (!tex)
				{
					m_editorLastTextureLoadFailed = true;
					texture.reset();
					polygon.SetExternalTexture(nullptr);
					return false;
				}

				texture = tex;
				texturePath = normalized;
				polygon.SetExternalTexture(texture.get());
				m_editorLastTextureLoadFailed = false;
				textureDirty = false;
				return true;
			}
			catch (...)
			{
				m_editorLastTextureLoadFailed = true;
				texture.reset();
				polygon.SetExternalTexture(nullptr);
				return false;
			}
		}

		void ResetToQuad(float width, float height)
		{
			const float hw = std::max(0.001f, width) * 0.5f;
			const float hh = std::max(0.001f, height) * 0.5f;
			vertices = {
				{ { -hw,  hh, 0.0f }, { 0.0f, 0.0f } },
				{ {  hw,  hh, 0.0f }, { 1.0f, 0.0f } },
				{ {  hw, -hh, 0.0f }, { 1.0f, 1.0f } },
				{ { -hw, -hh, 0.0f }, { 0.0f, 1.0f } },
			};
			meshDirty = true;
		}

		void ResetToTriangle(float radius)
		{
			radius = std::max(0.001f, radius);
			vertices.clear();
			vertices.reserve(3);
			for (int i = 0; i < 3; ++i)
			{
				const float t = -DirectX::XM_PIDIV2 + DirectX::XM_2PI * static_cast<float>(i) / 3.0f;
				Vertex3D v{};
				v.position = { std::cos(t) * radius, std::sin(t) * radius, 0.0f };
				vertices.push_back(v);
			}
			AssignAutoUvFromBounds();
			meshDirty = true;
		}

		void ResetToRegularPolygon(int sides, float radius)
		{
			sides = std::clamp(sides, 3, 64);
			radius = std::max(0.001f, radius);
			vertices.clear();
			vertices.reserve(static_cast<size_t>(sides));
			const float start = -DirectX::XM_PIDIV2;
			for (int i = 0; i < sides; ++i)
			{
				const float t = start + DirectX::XM_2PI * static_cast<float>(i) / static_cast<float>(sides);
				Vertex3D v{};
				v.position = { std::cos(t) * radius, std::sin(t) * radius, 0.0f };
				vertices.push_back(v);
			}
			AssignAutoUvFromBounds();
			meshDirty = true;
		}

		bool GetBounds(float& minX, float& minY, float& maxX, float& maxY) const
		{
			if (vertices.empty()) return false;
			minX = maxX = vertices[0].position.x;
			minY = maxY = vertices[0].position.y;
			for (const auto& v : vertices)
			{
				minX = std::min(minX, v.position.x);
				minY = std::min(minY, v.position.y);
				maxX = std::max(maxX, v.position.x);
				maxY = std::max(maxY, v.position.y);
			}
			return std::isfinite(minX) && std::isfinite(minY) && std::isfinite(maxX) && std::isfinite(maxY);
		}

		void AssignAutoUvFromBounds()
		{
			float minX = 0.0f, minY = 0.0f, maxX = 1.0f, maxY = 1.0f;
			if (!GetBounds(minX, minY, maxX, maxY)) return;
			const float w = std::max(0.0001f, maxX - minX);
			const float h = std::max(0.0001f, maxY - minY);
			for (auto& v : vertices)
			{
				v.uv.x = std::clamp((v.position.x - minX) / w, 0.0f, 1.0f);
				v.uv.y = std::clamp(1.0f - ((v.position.y - minY) / h), 0.0f, 1.0f);
			}
		}

		void EnsureValidGeometry()
		{
			if (vertices.size() < 3)
			{
				ResetToQuad(1.0f, 1.0f);
			}
			if (vertices.size() > 66)
			{
				vertices.resize(66);
				meshDirty = true;
			}
			for (auto& v : vertices)
			{
				SanitizeFloat(v.position.x, 0.0f);
				SanitizeFloat(v.position.y, 0.0f);
				SanitizeFloat(v.position.z, 0.0f);
				SanitizeFloat(v.uv.x, 0.0f);
				SanitizeFloat(v.uv.y, 0.0f);
				v.uv.x = std::clamp(v.uv.x, 0.0f, 1.0f);
				v.uv.y = std::clamp(v.uv.y, 0.0f, 1.0f);
			}
			if (autoUvFromBounds)
			{
				AssignAutoUvFromBounds();
			}
		}

		bool EnsureMeshBuilt()
		{
			EnsureValidGeometry();
			if (!meshDirty && polygon.HasCustomMesh()) return true;

			std::vector<SimpleVertex> outVertices;
			std::vector<uint32_t> outIndices;
			BuildSimpleMesh(outVertices, outIndices);
			if (outVertices.empty() || outIndices.empty()) return false;

			const bool ok = polygon.CreateCustomMesh(outVertices, outIndices);
			meshDirty = !ok;
			return ok;
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;

	private:
		static void SanitizeFloat(float& v, float fallback)
		{
			if (!std::isfinite(v)) v = fallback;
		}

		static DirectX::XMFLOAT3 Cross(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
		{
			return {
				a.y * b.z - a.z * b.y,
				a.z * b.x - a.x * b.z,
				a.x * b.y - a.y * b.x
			};
		}

		static DirectX::XMFLOAT3 Sub(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
		{
			return { a.x - b.x, a.y - b.y, a.z - b.z };
		}

		static DirectX::XMFLOAT3 Normalize3(const DirectX::XMFLOAT3& v, const DirectX::XMFLOAT3& fallback)
		{
			const float lenSq = v.x * v.x + v.y * v.y + v.z * v.z;
			if (lenSq <= 0.00000001f || !std::isfinite(lenSq)) return fallback;
			const float inv = 1.0f / std::sqrt(lenSq);
			return { v.x * inv, v.y * inv, v.z * inv };
		}

		DirectX::XMFLOAT3 ComputeNormal() const
		{
			if (vertices.size() < 3) return { 0.0f, 0.0f, 1.0f };
			for (size_t i = 1; i + 1 < vertices.size(); ++i)
			{
				const auto a = Sub(vertices[i].position, vertices[0].position);
				const auto b = Sub(vertices[i + 1].position, vertices[0].position);
				const auto n = Normalize3(Cross(a, b), { 0.0f, 0.0f, 1.0f });
				const float lenSq = n.x * n.x + n.y * n.y + n.z * n.z;
				if (lenSq > 0.5f) return n;
			}
			return { 0.0f, 0.0f, 1.0f };
		}

		void BuildSimpleMesh(std::vector<SimpleVertex>& outVertices, std::vector<uint32_t>& outIndices) const
		{
			outVertices.clear();
			outIndices.clear();
			if (vertices.size() < 3) return;

			const DirectX::XMFLOAT3 normal = ComputeNormal();
			const DirectX::XMFLOAT4 tangent{ 1.0f, 0.0f, 0.0f, 1.0f };
			const DirectX::XMUINT4 boneIndex{ 0, 0, 0, 0 };
			const DirectX::XMFLOAT4 boneWeight{ 0, 0, 0, 0 };

			outVertices.reserve(vertices.size());
			for (const auto& src : vertices)
			{
				outVertices.push_back({ src.position, normal, DirectX::XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f), src.uv, tangent, boneIndex, boneWeight });
			}

			for (uint32_t i = 1; i + 1 < static_cast<uint32_t>(vertices.size()); ++i)
			{
				outIndices.push_back(0);
				outIndices.push_back(i);
				outIndices.push_back(i + 1);
			}

			if (doubleSided)
			{
				for (uint32_t i = 1; i + 1 < static_cast<uint32_t>(vertices.size()); ++i)
				{
					outIndices.push_back(0);
					outIndices.push_back(i + 1);
					outIndices.push_back(i);
				}
			}
		}

		void DrawPhaseEditor();


		void DrawVertexEditor();

	};
}


void Register_cmp_Polygon3DRenderer(HotReload::HostContext& host, HotReload::SceneContext& scene);
