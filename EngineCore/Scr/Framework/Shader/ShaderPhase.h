#pragma once
#include <cstdint>

enum DrawPhase3D : std::uint32_t
{
	None = 0u,
	Lit = 1u << 0,
	Unlit = 1u << 1,
	Shadow = 1u << 2,
	Bright = 1u << 3,
	Cartoon = 1u << 4,
};

inline constexpr DrawPhase3D operator|(DrawPhase3D a, DrawPhase3D b)
{
	return static_cast<DrawPhase3D>(static_cast<std::uint32_t>(a) | static_cast<std::uint32_t>(b));
}

inline constexpr DrawPhase3D operator&(DrawPhase3D a, DrawPhase3D b)
{
	return static_cast<DrawPhase3D>(static_cast<std::uint32_t>(a) & static_cast<std::uint32_t>(b));
}

inline constexpr DrawPhase3D& operator|=(DrawPhase3D& a, DrawPhase3D b)
{
	a = a | b;
	return a;
}

// 旧名からの段階的な移行を許容する。enum の値とビット演算仕様は不変。
using eDrawPhase_3D = DrawPhase3D;
