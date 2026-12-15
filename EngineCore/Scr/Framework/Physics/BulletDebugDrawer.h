#pragma once

#include "Framework/Physics/PhysicsConfig.h"

#if USE_BULLET_PHYSICS

#include <btBulletDynamicsCommon.h>
#include <DirectXMath.h>

class DebugLineRenderer;

class BulletDebugDrawer : public btIDebugDraw
{
public:
	explicit BulletDebugDrawer(DebugLineRenderer* renderer);

	void setDebugMode(int debugMode) override { m_debugMode = debugMode; }
	int  getDebugMode() const override { return m_debugMode; }

	void drawLine(const btVector3& from, const btVector3& to, const btVector3& color) override;
	void drawContactPoint(const btVector3& PointOnB, const btVector3& normalOnB,
		btScalar distance, int lifeTime, const btVector3& color) override;

	void reportErrorWarning(const char* warningString) override;
	void draw3dText(const btVector3& location, const char* textString) override;

private:
	DebugLineRenderer* m_renderer = nullptr;
	int m_debugMode = btIDebugDraw::DBG_DrawWireframe;
};

#endif
