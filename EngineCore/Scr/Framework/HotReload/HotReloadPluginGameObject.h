#pragma once

#include <memory>
#include <string>
#include <vector>
#include <json.hpp>

#ifndef ENGINECORE_JSON_ALIAS_DEFINED
#define ENGINECORE_JSON_ALIAS_DEFINED
using Json = nlohmann::json;
#endif

#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Framework/Object/GameObject.h"
