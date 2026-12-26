#pragma once

void terminal_init(void);
void terminal_process_cmd(const char *cmd);
void terminal_print(const char *fmt, ...);
void terminal_edit_file(const char *path);
void terminal_cat_file(const char *path);
void terminal_list_files(void);
void terminal_remove_file(const char *path);
void terminal_move_file(const char *old, const char *new);
void terminal_run_file(const char *path);
void terminal_stop_runtime(void);
void terminal_clear(void);
void terminal_reboot(void);
void terminal_show_wifi(void);