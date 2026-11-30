#pragma once
inline int xTaskCreate(void (*f)(void*), const char*, int, void* arg, int, void*) { f(arg); return pdPASS; }
inline void vTaskDelete(void*) {}
