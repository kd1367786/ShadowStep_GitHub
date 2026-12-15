#include "Pch.h"
#include "Scr/Game/Player/PlayerSignals.h"

namespace
{
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_register_playerStateWait(PlayerSignals::playerStateWait);
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_register_playerStateWalk(PlayerSignals::playerStateWalk);
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_register_playerStateJump(PlayerSignals::playerStateJump);
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_register_playerLand(PlayerSignals::playerLand);
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_register_GameOver(PlayerSignals::GameOver);
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_register_GameClear(PlayerSignals::GameClear);
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_register_PlayerSafeZoneEnter(PlayerSignals::PlayerSafeZoneEnter);
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_register_PlayerDangerZoneEnter(PlayerSignals::PlayerDangerZoneEnter);
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_register_PlayerLightingZoneExit(PlayerSignals::PlayerLightingZoneExit);
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_register_PlayerAppear(PlayerSignals::PlayerAppear);
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_register_PlayerJumped(PlayerSignals::PlayerJumped);
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_register_PlayerLanded(PlayerSignals::PlayerLanded);
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_register_PlayerSunlightEnter(PlayerSignals::PlayerSunlightEnter);
}
