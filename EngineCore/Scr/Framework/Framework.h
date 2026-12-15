#pragma once

// よく使う Framework (基盤) ヘッダーをまとめる集約ヘッダー。エディタのヘッダーはここに入れない (Pch.h 側で取り込む)。

#include "Framework/Core/AssetsDX12.h"
#include "Framework/Shader/StandardShader/StandardShader.h"
#include "Framework/Shader/ShaderManager.h"
#include "Framework/Shader/ShaderPhase.h"
#include "Framework/Camera/Camera.h"
#include "Framework/Graphics/Resources/ConstantBuffer.h"
#include "Framework/Debug/GpuProfiler.h"
#include "Framework/Graphics/Device/DescriptorAllocator.h"
#include "Framework/Graphics/Device/Dx12Device.h"
#include "Framework/Debug/FPSCounter.h"

#include "Framework/Object/GameObject.h"
#include "Framework/Object/GameObjectFactory.h"

#include "Framework/Graphics/Geometry/Material.h"
#include "Framework/Graphics/Geometry/Mesh.h"
#include "Framework/Graphics/Geometry/Model.h"
#include "Framework/Graphics/Geometry/Polygon.h"
#include "Framework/Graphics/Geometry/TrailPolygon.h"
#include "Framework/Graphics/Pipeline/PipelineState.h"
#include "Framework/Graphics/Resources/Texture.h"
#include "Framework/Graphics/Resources/RenderTarget.h"

#include "Framework/NodeGraph/NodeGraphSignalRegistry.h"
#include "Framework/Data/CsvDatabase.h"

#include "Framework/Core/Transform.h"
#include "Framework/Audio/MyAudio.h"
#include "Framework/Effekseer/EffekseerManagerDX12.h"


#include "Framework/SaveLoad/SaveLoad.h"
#include "Framework/Input/Key.h"
#include "Framework/Input/Mouse.h"

#include "Framework/Physics/BulletDebugDrawer.h"
#include "Framework/Physics/CollisionMath.h"
#include "Framework/Physics/ModelColliderBuilder.h"
#include "Framework/Physics/PhysicsConfig.h"
#include "Framework/Physics/PhysicsEasy.h"
#include "Framework/Physics/PhysicsTypes.h"
#include "Framework/Physics/PhysicsWorld.h"


#include "Framework/Scene/SceneFactory.h"
#include "Framework/Scene/SceneManager.h"
#include "Framework/Scene/BaseScene.h"
#include "Framework/Scene/SceneId.h"
