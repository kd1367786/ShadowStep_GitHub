#pragma once

// Editor の機能を Framework/Runtime/EditorBridge に登録する（ImGuiManager の Init/Shutdown から呼ぶ）。
namespace EditorBridgeRegistration
{
	void Install();
	void Uninstall();
}
