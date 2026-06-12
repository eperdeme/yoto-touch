#pragma once
// Net task: WiFi -> SNTP -> Yoto auth -> library fetch -> cover prefetch.
// Runs on core 0; the LVGL UI task runs on core 1.

void net_task_start();
