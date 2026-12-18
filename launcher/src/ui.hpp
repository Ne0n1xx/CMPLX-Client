#pragma once

#include "core.hpp"
#include "imgui.h"

void UiInit();
void UiDraw(AppState& app);
void UiDrawUpdateOverlay();
float UiScale();
bool UiHitTest(int x, int y);

// Implemented in core.cpp (worker thread), used by the UI.
void StartLaunch(AppState& app);
void RefreshGameStatus(AppState& app);