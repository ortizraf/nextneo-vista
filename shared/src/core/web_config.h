#pragma once
void webConfigBeginMdns();   // before Wi-Fi connects (see web_config.cpp)
void webConfigBegin();       // starts the web task: serves the page once online (own task, not the LVGL loop)
