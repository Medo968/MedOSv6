#pragma once
#include "esp_err.h"

esp_err_t web_ide_start(void);
esp_err_t web_ide_stop(void);
void web_ide_terminal_output(const char *text);
void web_ide_terminal_clear(void);
void web_ide_open_editor(const char *path, const char *content);