#include "smc_core.h"

#include <stdio.h>
#include <string.h>

static void print_usage(void) {
    printf("Usage:\n");
    printf("  smc keys <all|temp|volt|power|fan>\n");
    printf("  smc write <KEY4> <INT>\n");
    printf("  smc help\n");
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

    if (strcmp(cmd, "keys") == 0) {
        if (argc != 3) {
            printf("Usage: smc keys <all|temp|volt|power|fan>\n");
            return 0;
        }

        KeyFilter filter = smc_parse_key_filter(argv[2]);
        if (filter == KEY_FILTER_INVALID) {
            printf("Unknown keys filter: %s\n", argv[2]);
            printf("Use one of: all, temp, volt, power, fan\n");
            return 0;
        }

        if (!smc_open_connection()) {
            return 1;
        }
        bool ok = smc_list_keys(filter);
        smc_close_connection();
        return ok ? 0 : 1;
    }

    if (strcmp(cmd, "write") == 0) {
        if (argc < 4) {
            printf("Usage: smc write <KEY4> <INT>\n");
            return 0;
        }

        const char *key = argv[2];
        if (strlen(key) != 4) {
            printf("Key must contain exactly 4 characters\n");
            return 0;
        }

        int value = 0;
        if (!smc_parse_int(argv[3], &value)) {
            printf("Value must be a valid integer\n");
            return 0;
        }

        if (!smc_open_connection()) {
            return 1;
        }
        bool ok = smc_write_key_fpe2(key, value);
        smc_close_connection();
        return ok ? 0 : 1;
    }

    print_usage();
    return 0;
}
