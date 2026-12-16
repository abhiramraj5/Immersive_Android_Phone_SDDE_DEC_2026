#pragma once

#include "imgui.h"
#include "player_state.hh"
#include <cstdint>
#include <d3d11.h>

namespace pmp::ui
{
	void SetD3D11Device(ID3D11Device* device);
	void ReleaseGpuResources();
	void SetTitleFont(ImFont* font);
	void ApplyHongKongNeonTheme();
	void PushPhoneNavKey(uint32_t vk);
	void RenderOverlay(PlayerController& controller, const ImVec2& displaySize);
	void HandleGamepadInput(PlayerController& controller);
}
