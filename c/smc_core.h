#ifndef SMC_CORE_H
#define SMC_CORE_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    KEY_FILTER_ALL = 0,
    KEY_FILTER_TEMP,
    KEY_FILTER_VOLT,
    KEY_FILTER_POWER,
    KEY_FILTER_FAN,
    KEY_FILTER_INVALID
} KeyFilter;

bool smc_open_connection(void);
void smc_close_connection(void);

bool smc_parse_int(const char *s, int *out);
KeyFilter smc_parse_key_filter(const char *arg);

bool smc_list_keys(KeyFilter filter);
bool smc_write_key_fpe2(const char *key, int value);

void smc_show_fans(void);
bool smc_get_fan_count(int *count_out);
bool smc_resolve_fan_target(int user_id, int fan_count, int *start, int *end);
bool smc_percent_to_rpm(int internal_id, int percent, int *rpm_out);
void smc_set_fan_mode(int id, const char *mode_str);
void smc_set_fan_speed(int id, int speed);
bool smc_reset_fan_control(void);

#endif
