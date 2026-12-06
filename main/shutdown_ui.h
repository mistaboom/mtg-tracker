#pragma once

// Call on the UI task. Progress is 0–100, or above 100 for a message
// without a bar. A null message dismisses the indicator.
void shutdown_ui_update(unsigned progress, const char *message);
