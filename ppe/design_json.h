#pragma once

#include "design.h"

#include <winrt/Windows.Data.Json.h>

using winrt::Windows::Data::Json::JsonObject;

JsonObject readJsonFile(const std::filesystem::path& path);
void writeJsonFile(const JsonObject& object, const std::filesystem::path& path);
DesignInput decodeDesign(const JsonObject& object);
JsonObject encodeDesign(const DesignInput& input);
