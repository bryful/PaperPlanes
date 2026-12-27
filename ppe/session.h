#pragma once

#include "design.h"

#include <optional>

struct WindowBounds
{
    int left;
    int top;
    int width;
    int height;
    bool maximized;
};

struct SessionState
{
    float dpi = 82.0f;
    bool actualSize = false;
    float panX = 0;
    float panY = 0;
    size_t selectedWing = 0;
    std::optional<WindowBounds> window;
    std::optional<DesignInput> design;
    bool unsaved = false;
    std::filesystem::path designPath;
    bool loadFailed = false;
};

SessionState readSession();
void backupSession();
void saveSession(const SessionState& session);
