#include "Framework/Physics/BulletDebugDrawer.h"
#include "Framework/Core/Logger.h"

#if USE_BULLET_PHYSICS

#include <Windows.h>
#include "Framework/Debug/DebugLineRenderer.h"

BulletDebugDrawer::BulletDebugDrawer(DebugLineRenderer* renderer)
	: m_renderer(renderer)
{
}

void BulletDebugDrawer::drawLine(const btVector3& from, const btVector3& to, const btVector3& color)
{
	if (!m_renderer) return;

	DirectX::XMFLOAT3 a{ from.x(), from.y(), from.z() };
	DirectX::XMFLOAT3 b{ to.x(), to.y(), to.z() };
	DirectX::XMFLOAT4 c{ color.x(), color.y(), color.z(), 1.0f };

	m_renderer->AddLine(a, b, c);
}

void BulletDebugDrawer::drawContactPoint(const btVector3& p, const btVector3& n,
	btScalar distance, int lifeTime, const btVector3& color)
{
	if (!m_renderer) return;

	btVector3 to = p + n * btScalar(0.2f);

	DirectX::XMFLOAT3 a{ p.x(), p.y(), p.z() };
	DirectX::XMFLOAT3 b{ to.x(), to.y(), to.z() };
	DirectX::XMFLOAT4 c{ color.x(), color.y(), color.z(), 1.0f };

	m_renderer->AddLine(a, b, c);
}

void BulletDebugDrawer::reportErrorWarning(const char* warningString)
{
	if (warningString)
	{
		Debug::Logger::Instance().Warn("Bullet", "%s", warningString);
	}
}

void BulletDebugDrawer::draw3dText(const btVector3& location, const char* textString)
{
	(void)location;
	(void)textString;
}

#endif
