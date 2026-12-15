#pragma once

#include "PhysicsConfig.h"
#include "Framework/Core/EngineCoreAPI.h"

#include <cmath>
#include <memory>
#include <vector>
#include <DirectXMath.h>

struct Transform;
class ModelWork;
class ModelData;

#if USE_BULLET_PHYSICS
#include <btBulletDynamicsCommon.h>
#endif

namespace Physics
{
#if USE_BULLET_PHYSICS

	struct BuiltMeshShape
	{
		btTriangleMesh* triangleMesh = nullptr;
		btCollisionShape* shape = nullptr;
	};

	ENGINECORE_API BuiltMeshShape BuildStaticTriangleMeshShapeFromModel(
		const ModelWork& model,
		const Transform& ownerTransform,
		bool includeSkinned = false);

	ENGINECORE_API BuiltMeshShape BuildStaticTriangleMeshShapeFromModelData(
		const std::shared_ptr<ModelData>& modelData,
		const Transform& ownerTransform,
		bool includeSkinned = false);

	// Immutable ModelData static collider fast path. The expensive local triangle/BVH data is
	// cached once per ModelData; each caller receives only a lightweight scaled wrapper that it
	// owns. This is intended for repeated environment instances using the shared AssetsDX12 model.
	// Non-blocking query used during scene transitions. These never build a BVH.
	ENGINECORE_API bool IsCachedStaticTriangleMeshShapeReadyFromModelData(
		const std::shared_ptr<ModelData>& modelData,
		bool includeSkinned = false);

	ENGINECORE_API btCollisionShape* TryGetCachedStaticTriangleMeshShapeFromModelData(
		const std::shared_ptr<ModelData>& modelData,
		bool includeSkinned = false);

	ENGINECORE_API btCollisionShape* BuildCachedStaticTriangleMeshShapeFromModelData(
		const std::shared_ptr<ModelData>& modelData,
		bool includeSkinned = false);

	// Static Mesh 専用。描画で使う完全な ownerWorld を頂点へ焼き込み、
	// 非等方親Scale + 子Rotationで生じる shear をBulletのTRS分解で失わない。
	ENGINECORE_API BuiltMeshShape BuildStaticTriangleMeshShapeFromModelWorldBaked(
		const ModelWork& model,
		const DirectX::XMFLOAT4X4& ownerWorld,
		bool includeSkinned = false);

	ENGINECORE_API BuiltMeshShape BuildStaticTriangleMeshShapeFromModelDataWorldBaked(
		const std::shared_ptr<ModelData>& modelData,
		const DirectX::XMFLOAT4X4& ownerWorld,
		bool includeSkinned = false);


	ENGINECORE_API BuiltMeshShape BuildDynamicTriangleMeshShapeFromModelGImpact(
		const ModelWork& model,
		const Transform& ownerTransform,
		bool includeSkinned = true);

	ENGINECORE_API BuiltMeshShape BuildDynamicTriangleMeshShapeFromModelDataGImpact(
		const std::shared_ptr<ModelData>& modelData,
		const Transform& ownerTransform,
		bool includeSkinned = true);

	// ---- アニメーションに追従する当たり判定 ----
	//
	// 通常のメッシュColliderは、頂点を1度だけ焼き込んで形を作る。
	// そのためモデルをアニメーションさせても、判定は素の（バインドポーズの）形のまま動かない。
	//
	// ここではノード / ボーンごとに凸包を1つ作り、btCompoundShape の子として並べる。
	// 毎フレーム差し替えるのは子の姿勢だけなので、形そのものの作り直しが要らない。
	// ボーン単位の凸包なので厳密な表面ではないが、腕を振れば腕の判定が動く。
	struct AnimatedColliderPart
	{
		// どの MeshPart のノード行列を使うか。
		int meshPartIndex = -1;
		// スキン行列（ModelWork::GetSkinMatrices）の添字。-1 ならスキン無しでノードだけ追う。
		int jointIndex = -1;
		// btCompoundShape の子の添字。
		int childIndex = -1;
	};

	struct BuiltAnimatedShape
	{
		btCompoundShape* shape = nullptr;
		std::vector<AnimatedColliderPart> parts;
		// 上限を超えて捨てたボーン数。0 以外なら Inspector へ出して気付けるようにする。
		int droppedPartCount = 0;
	};

	// アニメーション行列と Entity の Scale を、btCompoundShape の子が表せる形へ落とす。
	//
	// 子は回転と平行移動しか持てないので、Scale は子形状の localScaling へ回すしかない。
	// Entity の Scale が非等方で、しかも子が回っていると、本来は shear になるため
	// Bullet では厳密に表せない。Entity Scale を回転より先に掛けてから分解すると
	// 誤差が一番小さくなる（等方 Scale なら完全に一致する）。
	//
	// ヘッダーに inline で置いてあるのは、同じ式を単体テストから直接叩けるようにするため。
	struct AnimatedChildPose
	{
		btVector3 childScale{ 1.0f, 1.0f, 1.0f };
		btTransform childTransform;
		bool valid = false;
	};

	inline AnimatedChildPose MakeAnimatedChildPose(
		const DirectX::XMMATRIX& animatedMatrix,
		const btVector3& compoundScale)
	{
		using namespace DirectX;

		AnimatedChildPose out{};
		out.childTransform.setIdentity();

		const auto tryDecompose = [](const XMMATRIX& m,
			XMFLOAT3& outScale, XMFLOAT4& outRot, XMFLOAT3& outTrans) -> bool
			{
				XMVECTOR vScale{}, vRot{}, vTrans{};
				if (!XMMatrixDecompose(&vScale, &vRot, &vTrans, m)) return false;

				XMStoreFloat3(&outScale, vScale);
				XMStoreFloat4(&outRot, vRot);
				XMStoreFloat3(&outTrans, vTrans);

				const float values[10] = {
					outScale.x, outScale.y, outScale.z,
					outRot.x, outRot.y, outRot.z, outRot.w,
					outTrans.x, outTrans.y, outTrans.z };
				for (float v : values)
				{
					if (!std::isfinite(v)) return false;
				}
				return true;
			};

		// 鏡像ボーンで負のScaleが出ることがある。凸包は裏返せないので絶対値で扱う。
		const auto safeScale = [](float a, float b) -> float
			{
				return (std::max)(std::fabs(a) * std::fabs(b), 1.0e-4f);
			};

		XMFLOAT3 scale{}; XMFLOAT4 rot{}; XMFLOAT3 trans{};

		// 1) Entity Scale を回転より先に掛けてから分解する。
		//    等方 Scale なら完全に一致し、非等方でも誤差がいちばん小さい。
		const XMMATRIX full = XMMatrixMultiply(
			animatedMatrix,
			XMMatrixScaling(compoundScale.x(), compoundScale.y(), compoundScale.z()));
		if (tryDecompose(full, scale, rot, trans))
		{
			out.childScale = btVector3(
				safeScale(scale.x, 1.0f), safeScale(scale.y, 1.0f), safeScale(scale.z, 1.0f));
			out.childTransform.setRotation(btQuaternion(rot.x, rot.y, rot.z, rot.w));
			out.childTransform.setOrigin(btVector3(trans.x, trans.y, trans.z));
			out.valid = true;
			return out;
		}

		// 2) 非等方 Scale と回転が重なると shear になり、上の分解が失敗することがある。
		//    その時はアニメーション行列だけを分解し、Entity Scale は
		//    子形状と原点へ別々に掛ける。厳密ではないが、
		//    ここで諦めると当たり判定がバインドポーズのまま固まってしまう。
		if (tryDecompose(animatedMatrix, scale, rot, trans))
		{
			out.childScale = btVector3(
				safeScale(scale.x, compoundScale.x()),
				safeScale(scale.y, compoundScale.y()),
				safeScale(scale.z, compoundScale.z()));
			out.childTransform.setRotation(btQuaternion(rot.x, rot.y, rot.z, rot.w));
			out.childTransform.setOrigin(btVector3(
				trans.x * compoundScale.x(),
				trans.y * compoundScale.y(),
				trans.z * compoundScale.z()));
			out.valid = true;
			return out;
		}

		return out;
	}

	// アニメーションに追従できるモデルか。ノードが動くか、スキンを持つ場合だけ true。
	ENGINECORE_API bool ModelCanFollowAnimationCollider(const ModelWork& model);

	ENGINECORE_API BuiltAnimatedShape BuildAnimatedCompoundShapeFromModel(
		const ModelWork& model,
		int maxParts = 96,
		float minBoneWeight = 0.25f);

	// 毎フレーム呼ぶ。子の姿勢をモデルの「今の」アニメーション行列へ合わせる。
	// shape の localScaling（Entity の Scale）は Bullet 側の値をそのまま尊重する。
	ENGINECORE_API bool UpdateAnimatedCompoundShape(
		btCompoundShape* shape,
		const std::vector<AnimatedColliderPart>& parts,
		const ModelWork& model);

	ENGINECORE_API btConvexHullShape* BuildConvexHullShapeFromModel(
		const ModelWork& model,
		const Transform& ownerTransform,
		bool includeSkinned = false);

	ENGINECORE_API btConvexHullShape* BuildConvexHullShapeFromModelData(
		const std::shared_ptr<ModelData>& modelData,
		const Transform& ownerTransform,
		bool includeSkinned = false);

#endif
}
