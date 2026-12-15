#pragma once

#include <string>
#include <string_view>

#include <magic_enum.hpp>

#ifndef FACTORY_REGISTRATION_STRINGIFY_INNER
#define FACTORY_REGISTRATION_STRINGIFY_INNER(x) #x
#endif

#ifndef FACTORY_REGISTRATION_STRINGIFY
#define FACTORY_REGISTRATION_STRINGIFY(x) FACTORY_REGISTRATION_STRINGIFY_INNER(x)
#endif

#ifndef FACTORY_REGISTRATION_TYPE_KEY
#define FACTORY_REGISTRATION_TYPE_KEY(TYPE) FACTORY_REGISTRATION_STRINGIFY(TYPE)
#endif

namespace FactoryRegistration
{
	template<class Enum>
	inline std::string EnumName(Enum value)
	{
		return std::string(magic_enum::enum_name(value));
	}

	inline std::string MakeCommandLabel(std::string_view key, std::string_view suffix)
	{
		std::string label(key);
		label += suffix;
		return label;
	}

	inline std::string MakePrefixedCommandLabel(std::string_view prefix, std::string_view key)
	{
		std::string label(prefix);
		label += key;
		return label;
	}
}
