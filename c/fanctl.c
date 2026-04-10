#include "smc_core.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static void print_usage(void) {
    printf("Usage:\n");
    printf("  fanctl status\n");
    printf("  fanctl mode <id> <auto|manual>\n");
    printf("  fanctl speed <percent|rpm> <id> <value>\n");
    printf("  id=0 -> all fans, id=1..N -> fan #1..N\n");
    printf("  fanctl reset\n");
    printf("  fanctl help\n");
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage();
        return 0;
    }

    const char *cmd = argv[1];

    if (strcmp(cmd, "help") == 0) {
        print_usage();
        return 0;
    }

    if (strcmp(cmd, "status") == 0) {
        if (!smc_open_connection()) {
            return 1;
        }
        smc_show_fans();
        smc_close_connection();
        return 0;
    }

    if (strcmp(cmd, "mode") == 0) {
        int user_id = 0;
        if (argc < 4 || !smc_parse_int(argv[2], &user_id)) {
            printf("Usage: fanctl mode <id> <auto|manual>\n");
            return 0;
        }

        if (user_id < 0) {
            printf("Usage: fanctl mode <id> <auto|manual>\n");
            return 0;
        }

        const char *mode = argv[3];
        const char *normalizedMode = NULL;
        if (strcmp(mode, "auto") == 0 || strcmp(mode, "automatic") == 0) {
            normalizedMode = "auto";
        } else if (strcmp(mode, "manual") == 0 || strcmp(mode, "forced") == 0) {
            normalizedMode = "manual";
        } else {
            printf("Unknown mode: %s\n", mode);
            printf("Use auto or manual\n");
            return 0;
        }

        if (!smc_open_connection()) {
            return 1;
        }

        int fanCount = 0;
        if (!smc_get_fan_count(&fanCount)) {
            smc_close_connection();
            return 1;
        }

        int start = 0;
        int end = 0;
        if (!smc_resolve_fan_target(user_id, fanCount, &start, &end)) {
            printf("Error: invalid fan id %d (available: 0..%d)\n", user_id, fanCount);
            smc_close_connection();
            return 0;
        }

        for (int i = start; i < end; i++) {
            smc_set_fan_mode(i, normalizedMode);
        }
        smc_close_connection();

        if (user_id == 0) {
            printf("Set all fans mode to %s\n", normalizedMode);
        } else {
            printf("Set fan #%d mode to %s\n", user_id, normalizedMode);
        }
        return 0;
    }

    if (strcmp(cmd, "speed") == 0) {
        if (argc < 5) {
            printf("Usage: fanctl speed <percent|rpm> <id> <value>\n");
            return 0;
        }

        const char *speedMode = argv[2];
        bool isPercent = false;
        if (strcmp(speedMode, "percent") == 0) {
            isPercent = true;
        } else if (strcmp(speedMode, "rpm") == 0) {
            isPercent = false;
        } else {
            printf("Unknown speed mode: %s\n", speedMode);
            printf("Use percent or rpm\n");
            return 0;
        }

        int user_id = 0;
        int value = 0;
        if (!smc_parse_int(argv[3], &user_id) || !smc_parse_int(argv[4], &value)) {
            printf("Usage: fanctl speed <percent|rpm> <id> <value>\n");
            return 0;
        }

        if (user_id < 0) {
            printf("Usage: fanctl speed <percent|rpm> <id> <value>\n");
            return 0;
        }
        if (isPercent && (value < 0 || value > 100)) {
            printf("Percent must be in range 0..100\n");
            return 0;
        }
        if (!isPercent && value < 0) {
            printf("RPM must be >= 0\n");
            return 0;
        }

        if (!smc_open_connection()) {
            return 1;
        }

        int fanCount = 0;
        if (!smc_get_fan_count(&fanCount)) {
            smc_close_connection();
            return 1;
        }

        int start = 0;
        int end = 0;
        if (!smc_resolve_fan_target(user_id, fanCount, &start, &end)) {
            printf("Error: invalid fan id %d (available: 0..%d)\n", user_id, fanCount);
            smc_close_connection();
            return 0;
        }

        bool allApplied = true;
        for (int i = start; i < end; i++) {
            int rpm = value;
            if (isPercent) {
                if (!smc_percent_to_rpm(i, value, &rpm)) {
                    allApplied = false;
                    continue;
                }
            }
#if defined(__arm64__) || defined(__aarch64__)
            smc_set_fan_speed(i, rpm);
#else
            smc_set_fan_mode(i, "forced");
            smc_set_fan_speed(i, rpm);
#endif
        }
        smc_close_connection();

        if (!allApplied) {
            printf("Some fans could not apply requested speed\n");
        }

        if (isPercent) {
            if (user_id == 0) {
                printf("Set all fans target speed to %d%%\n", value);
            } else {
                printf("Set fan #%d target speed to %d%%\n", user_id, value);
            }
        } else {
            if (user_id == 0) {
                printf("Set all fans target rpm to %d\n", value);
            } else {
                printf("Set fan #%d target rpm to %d\n", user_id, value);
            }
        }
        return 0;
    }

    if (strcmp(cmd, "reset") == 0) {
#if defined(__arm64__) || defined(__aarch64__)
        if (!smc_open_connection()) {
            return 1;
        }
        if (smc_reset_fan_control()) {
            printf("Fan control reset to automatic\n");
        } else {
            printf("Unable to reset fan control\n");
        }
        smc_close_connection();
#else
        printf("reset is only needed on Apple Silicon\n");
#endif
        return 0;
    }

    print_usage();
    return 0;
}
