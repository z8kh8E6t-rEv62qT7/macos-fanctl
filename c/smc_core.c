#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include "smc_core.h"

#include <errno.h>
#include <limits.h>
#include <mach/mach_error.h>
#include <mach/mach_init.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if !defined(__APPLE__)
#warning This utility is intended for macOS.
#endif

#define SMC_KERNEL_INDEX 2
#define SMC_CMD_READ 5
#define SMC_CMD_WRITE 6
#define SMC_CMD_READ_INDEX 8
#define SMC_CMD_READ_KEY_INFO 9
#define FOURCC(a, b, c, d) \
    ((uint32_t)(uint8_t)(a) << 24 | (uint32_t)(uint8_t)(b) << 16 | \
     (uint32_t)(uint8_t)(c) << 8 | (uint32_t)(uint8_t)(d))

typedef struct {
    uint8_t major;
    uint8_t minor;
    uint8_t build;
    uint8_t reserved;
    uint16_t release;
} SMCVers_t;

typedef struct {
    uint16_t version;
    uint16_t length;
    uint32_t cpuPLimit;
    uint32_t gpuPLimit;
    uint32_t memPLimit;
} SMCLimitData_t;

typedef struct {
    uint32_t dataSize;
    uint32_t dataType;
    uint8_t dataAttributes;
} SMCKeyInfo_t;

typedef struct {
    uint32_t key;
    SMCVers_t vers;
    SMCLimitData_t pLimitData;
    SMCKeyInfo_t keyInfo;
    uint8_t result;
    uint8_t status;
    uint8_t data8;
    uint32_t data32;
    uint8_t bytes[32];
} SMCKeyData_t;

typedef struct {
    char key[5];
    uint32_t dataSize;
    char dataType[5];
    uint8_t bytes[32];
} SMCVal_t;

static io_connect_t conn = MACH_PORT_NULL;
static int fanModeLower = -1; // -1 unknown, 0 false, 1 true

_Static_assert(sizeof(SMCKeyData_t) == 80, "SMCKeyData_t size must be 80 bytes");

static const char *kr_msg(kern_return_t kr) {
    const char *msg = mach_error_string(kr);
    return msg != NULL ? msg : "unknown error";
}

static uint32_t make_key(const char *key) {
    uint32_t value = 0;
    for (int i = 0; i < 4; i++) {
        value = (value << 8) | (uint8_t)key[i];
    }
    return value;
}

static void key_to_str(uint32_t value, char out[5]) {
    out[0] = (char)((value >> 24) & 0xffu);
    out[1] = (char)((value >> 16) & 0xffu);
    out[2] = (char)((value >> 8) & 0xffu);
    out[3] = (char)(value & 0xffu);
    out[4] = '\0';
}

static bool value_has_nonzero_bytes(const uint8_t bytes[32]) {
    for (int i = 0; i < 32; i++) {
        if (bytes[i] != 0) {
            return true;
        }
    }
    return false;
}

static bool is_zero_key_allowed(const char *key) {
    return strcmp(key, "FS! ") == 0 ||
           strcmp(key, "F0Md") == 0 ||
           strcmp(key, "F1Md") == 0 ||
           strcmp(key, "F0md") == 0 ||
           strcmp(key, "F1md") == 0;
}

static kern_return_t smc_call(uint32_t index, SMCKeyData_t *input, SMCKeyData_t *output) {
    size_t outputSize = sizeof(*output);
    return IOConnectCallStructMethod(conn, index, input, sizeof(*input), output, &outputSize);
}

static kern_return_t smc_read(SMCVal_t *value) {
    SMCKeyData_t input = {0};
    SMCKeyData_t output = {0};

    input.key = make_key(value->key);
    input.data8 = SMC_CMD_READ_KEY_INFO;

    kern_return_t result = smc_call(SMC_KERNEL_INDEX, &input, &output);
    if (result != KERN_SUCCESS) {
        return result;
    }

    value->dataSize = output.keyInfo.dataSize;
    key_to_str(output.keyInfo.dataType, value->dataType);

    input.keyInfo.dataSize = output.keyInfo.dataSize;
    input.data8 = SMC_CMD_READ;
    result = smc_call(SMC_KERNEL_INDEX, &input, &output);
    if (result != KERN_SUCCESS) {
        return result;
    }

    memset(value->bytes, 0, sizeof(value->bytes));
    if (value->dataSize > sizeof(value->bytes)) {
        return kIOReturnBadArgument;
    }
    memcpy(value->bytes, output.bytes, value->dataSize);
    return KERN_SUCCESS;
}

static kern_return_t smc_write(const SMCVal_t *value) {
    SMCKeyData_t input = {0};
    SMCKeyData_t output = {0};

    memcpy(input.bytes, value->bytes, sizeof(value->bytes));
    input.key = make_key(value->key);
    input.data8 = SMC_CMD_WRITE;
    input.keyInfo.dataSize = value->dataSize;

    kern_return_t result = smc_call(SMC_KERNEL_INDEX, &input, &output);
    if (result != KERN_SUCCESS) {
        return result;
    }
    if (output.result != 0) {
        return kIOReturnError;
    }
    return KERN_SUCCESS;
}

static bool write_with_retry(const SMCVal_t *value, int max_attempts, useconds_t delay_micros) {
    for (int i = 0; i < max_attempts; i++) {
        if (smc_write(value) == KERN_SUCCESS) {
            return true;
        }
        if (i + 1 < max_attempts) {
            usleep(delay_micros);
        }
    }
    return false;
}

bool smc_open_connection(void) {
    io_iterator_t iterator = 0;
    io_object_t device = 0;
    CFMutableDictionaryRef matchingDictionary = IOServiceMatching("AppleSMC");

    kern_return_t result = IOServiceGetMatchingServices(kIOMainPortDefault, matchingDictionary, &iterator);
    if (result != KERN_SUCCESS) {
        fprintf(stderr, "Error IOServiceGetMatchingServices(): %s\n", kr_msg(result));
        return false;
    }

    device = IOIteratorNext(iterator);
    IOObjectRelease(iterator);
    if (device == 0) {
        fprintf(stderr, "Error IOIteratorNext(): %s\n", kr_msg(result));
        return false;
    }

    result = IOServiceOpen(device, mach_task_self(), 0, &conn);
    IOObjectRelease(device);
    if (result != KERN_SUCCESS) {
        fprintf(stderr, "Error IOServiceOpen(): %s\n", kr_msg(result));
        return false;
    }
    return true;
}

void smc_close_connection(void) {
    if (conn != MACH_PORT_NULL) {
        kern_return_t result = IOServiceClose(conn);
        if (result != KERN_SUCCESS) {
            fprintf(stderr, "error close smc connection: %s\n", kr_msg(result));
        }
        conn = MACH_PORT_NULL;
    }
}

static void fan_mode_key(int id, char *buf, size_t buf_len) {
#if defined(__arm64__) || defined(__aarch64__)
    if (fanModeLower == -1) {
        SMCVal_t probe = {0};
        strncpy(probe.key, "F0md", sizeof(probe.key) - 1);
        fanModeLower = (smc_read(&probe) == KERN_SUCCESS && probe.dataSize > 0) ? 1 : 0;
    }
    snprintf(buf, buf_len, fanModeLower == 1 ? "F%dmd" : "F%dMd", id);
#else
    snprintf(buf, buf_len, "F%dMd", id);
#endif
}

static bool get_value_double(const char *key, double *out) {
    SMCVal_t value = {0};
    strncpy(value.key, key, sizeof(value.key) - 1);

    kern_return_t result = smc_read(&value);
    if (result != KERN_SUCCESS) {
        fprintf(stderr, "Error read(%s): %s\n", key, kr_msg(result));
        return false;
    }

    if (value.dataSize == 0) {
        return false;
    }

    if (!value_has_nonzero_bytes(value.bytes) && !is_zero_key_allowed(value.key)) {
        return false;
    }

    switch (make_key(value.dataType)) {
    case FOURCC('u', 'i', '8', ' '):
        *out = (double)value.bytes[0];
        return true;
    case FOURCC('u', 'i', '1', '6'):
        *out = (double)((uint16_t)((value.bytes[0] << 8) | value.bytes[1]));
        return true;
    case FOURCC('u', 'i', '3', '2'):
        *out = (double)((uint32_t)((value.bytes[0] << 24) | (value.bytes[1] << 16) |
                                   (value.bytes[2] << 8) | value.bytes[3]));
        return true;
    case FOURCC('s', 'p', '1', 'e'):
        *out = ((double)(value.bytes[0] * 256 + value.bytes[1])) / 16384.0;
        return true;
    case FOURCC('s', 'p', '3', 'c'):
        *out = ((double)(value.bytes[0] * 256 + value.bytes[1])) / 4096.0;
        return true;
    case FOURCC('s', 'p', '4', 'b'):
        *out = ((double)(value.bytes[0] * 256 + value.bytes[1])) / 2048.0;
        return true;
    case FOURCC('s', 'p', '5', 'a'):
        *out = ((double)(value.bytes[0] * 256 + value.bytes[1])) / 1024.0;
        return true;
    case FOURCC('s', 'p', '6', '9'):
        *out = ((double)(value.bytes[0] * 256 + value.bytes[1])) / 512.0;
        return true;
    case FOURCC('s', 'p', '7', '8'):
        *out = ((double)((int)value.bytes[0] * 256 + (int)value.bytes[1])) / 256.0;
        return true;
    case FOURCC('s', 'p', '8', '7'):
        *out = ((double)((int)value.bytes[0] * 256 + (int)value.bytes[1])) / 128.0;
        return true;
    case FOURCC('s', 'p', '9', '6'):
        *out = ((double)((int)value.bytes[0] * 256 + (int)value.bytes[1])) / 64.0;
        return true;
    case FOURCC('s', 'p', 'a', '5'):
        *out = ((double)(value.bytes[0] * 256 + value.bytes[1])) / 32.0;
        return true;
    case FOURCC('s', 'p', 'b', '4'):
        *out = ((double)((int)value.bytes[0] * 256 + (int)value.bytes[1])) / 16.0;
        return true;
    case FOURCC('s', 'p', 'f', '0'):
        *out = (double)((int)value.bytes[0] * 256 + (int)value.bytes[1]);
        return true;
    case FOURCC('f', 'p', 'e', '2'):
        *out = (double)(((int)value.bytes[0] << 6) + ((int)value.bytes[1] >> 2));
        return true;
    case FOURCC('f', 'l', 't', ' '): {
        float f = 0;
        memcpy(&f, value.bytes, sizeof(float));
        *out = (double)f;
        return true;
    }
    default:
        return false;
    }
}

static bool get_value_string(const char *key, char *out, size_t out_len) {
    SMCVal_t value = {0};
    strncpy(value.key, key, sizeof(value.key) - 1);

    kern_return_t result = smc_read(&value);
    if (result != KERN_SUCCESS) {
        fprintf(stderr, "Error read(): %s\n", kr_msg(result));
        return false;
    }

    if (value.dataSize == 0 || !value_has_nonzero_bytes(value.bytes)) {
        return false;
    }

    if (strcmp(value.dataType, "{fds") != 0) {
        fprintf(stderr, "unsupported data type %s for key: %s\n", value.dataType, key);
        return false;
    }

    size_t str_len = 0;
    for (int i = 4; i < 16 && str_len + 1 < out_len; i++) {
        char c = (char)value.bytes[i];
        if (c == '\0') {
            break;
        }
        out[str_len++] = c;
    }
    out[str_len] = '\0';

    while (str_len > 0 && out[str_len - 1] == ' ') {
        out[--str_len] = '\0';
    }
    return str_len > 0;
}

static void print_smc_error(const char *operation, const char *key, kern_return_t result) {
    fprintf(stderr, "[%s] %s failed: %s (0x%x)\n", key, operation, kr_msg(result), (unsigned int)result);
}

#if defined(__arm64__) || defined(__aarch64__)
static bool retry_mode_write(int fanId, int max_attempts) {
    char modeKey[16];
    fan_mode_key(fanId, modeKey, sizeof(modeKey));

    SMCVal_t mode = {0};
    strncpy(mode.key, modeKey, sizeof(mode.key) - 1);
    kern_return_t result = smc_read(&mode);
    if (result != KERN_SUCCESS) {
        print_smc_error("read", modeKey, result);
        return false;
    }

    mode.bytes[0] = 1;
    return write_with_retry(&mode, max_attempts, 100000);
}
#endif

static bool unlock_fan_control(int fanId) {
    char modeKey[16];
    fan_mode_key(fanId, modeKey, sizeof(modeKey));

    SMCVal_t mode = {0};
    strncpy(mode.key, modeKey, sizeof(mode.key) - 1);
    kern_return_t modeRead = smc_read(&mode);
    if (modeRead != KERN_SUCCESS) {
        print_smc_error("read", modeKey, modeRead);
        return false;
    }

    mode.bytes[0] = 1;
    if (smc_write(&mode) == KERN_SUCCESS) {
        return true;
    }

    SMCVal_t ftst = {0};
    strncpy(ftst.key, "Ftst", sizeof(ftst.key) - 1);
    if (smc_read(&ftst) != KERN_SUCCESS || ftst.dataSize == 0) {
        return false;
    }

    if (ftst.bytes[0] == 1) {
#if defined(__arm64__) || defined(__aarch64__)
        return retry_mode_write(fanId, 20);
#else
        return false;
#endif
    }

    ftst.bytes[0] = 1;
    if (!write_with_retry(&ftst, 100, 50000)) {
        return false;
    }

    usleep(3000000);
#if defined(__arm64__) || defined(__aarch64__)
    return retry_mode_write(fanId, 300);
#else
    return false;
#endif
}

bool smc_reset_fan_control(void) {
    SMCVal_t ftst = {0};
    strncpy(ftst.key, "Ftst", sizeof(ftst.key) - 1);

    if (smc_read(&ftst) == KERN_SUCCESS && ftst.dataSize > 0) {
        if (ftst.bytes[0] == 0) {
            return true;
        }
        ftst.bytes[0] = 0;
        return write_with_retry(&ftst, 10, 50000);
    }

    double fanCountRaw = 0;
    if (!get_value_double("FNum", &fanCountRaw)) {
        return false;
    }

    bool success = true;
    for (int i = 0; i < (int)fanCountRaw; i++) {
        char modeKey[16];
        fan_mode_key(i, modeKey, sizeof(modeKey));

        SMCVal_t mode = {0};
        strncpy(mode.key, modeKey, sizeof(mode.key) - 1);
        kern_return_t result = smc_read(&mode);
        if (result != KERN_SUCCESS) {
            continue;
        }
        if (mode.bytes[0] == 0) {
            continue;
        }

        mode.bytes[0] = 0;
        if (!write_with_retry(&mode, 10, 50000)) {
            success = false;
        }
    }
    return success;
}

void smc_set_fan_mode(int id, const char *mode_str) {
    bool forced = strcmp(mode_str, "manual") == 0 || strcmp(mode_str, "forced") == 0;

#if defined(__arm64__) || defined(__aarch64__)
    if (forced) {
        if (!unlock_fan_control(id)) {
            return;
        }
    } else {
        char modeKey[16];
        fan_mode_key(id, modeKey, sizeof(modeKey));

        double ignored = 0;
        if (get_value_double(modeKey, &ignored)) {
            SMCVal_t mode = {0};
            strncpy(mode.key, modeKey, sizeof(mode.key) - 1);
            kern_return_t readResult = smc_read(&mode);
            if (readResult != KERN_SUCCESS) {
                print_smc_error("read", modeKey, readResult);
                return;
            }
            if (mode.bytes[0] != 0) {
                mode.bytes[0] = 0;
                if (!write_with_retry(&mode, 10, 50000)) {
                    return;
                }
            }
        }

        char targetKey[16];
        snprintf(targetKey, sizeof(targetKey), "F%dTg", id);

        SMCVal_t target = {0};
        strncpy(target.key, targetKey, sizeof(target.key) - 1);
        kern_return_t result = smc_read(&target);
        if (result != KERN_SUCCESS) {
            print_smc_error("read", targetKey, result);
            return;
        }

        float zero = 0.0f;
        memcpy(target.bytes, &zero, sizeof(float));
        if (!write_with_retry(&target, 10, 50000)) {
            return;
        }
    }
#else
    char key[16];
    snprintf(key, sizeof(key), "F%dMd", id);

    double keyExists = 0;
    if (get_value_double(key, &keyExists)) {
        SMCVal_t mode = {0};
        strncpy(mode.key, key, sizeof(mode.key) - 1);
        kern_return_t result = smc_read(&mode);
        if (result != KERN_SUCCESS) {
            fprintf(stderr, "Error read fan mode: %s\n", kr_msg(result));
            return;
        }

        memset(mode.bytes, 0, sizeof(mode.bytes));
        mode.bytes[0] = forced ? 1 : 0;
        result = smc_write(&mode);
        if (result != KERN_SUCCESS) {
            fprintf(stderr, "Error write: %s\n", kr_msg(result));
            return;
        }
    }

    double fansModeRaw = 0;
    int fansMode = get_value_double("FS! ", &fansModeRaw) ? (int)fansModeRaw : 0;
    uint8_t newMode = 0;

    if (fansMode == 0 && id == 0 && forced) {
        newMode = 1;
    } else if (fansMode == 0 && id == 1 && forced) {
        newMode = 2;
    } else if (fansMode == 1 && id == 0 && !forced) {
        newMode = 0;
    } else if (fansMode == 1 && id == 1 && forced) {
        newMode = 3;
    } else if (fansMode == 2 && id == 1 && !forced) {
        newMode = 0;
    } else if (fansMode == 2 && id == 0 && forced) {
        newMode = 3;
    } else if (fansMode == 3 && id == 0 && !forced) {
        newMode = 2;
    } else if (fansMode == 3 && id == 1 && !forced) {
        newMode = 1;
    }

    if (fansMode == (int)newMode) {
        return;
    }

    SMCVal_t value = {0};
    strncpy(value.key, "FS! ", sizeof(value.key) - 1);
    kern_return_t result = smc_read(&value);
    if (result != KERN_SUCCESS) {
        fprintf(stderr, "Error read fan mode: %s\n", kr_msg(result));
        return;
    }

    memset(value.bytes, 0, sizeof(value.bytes));
    value.bytes[1] = newMode;
    result = smc_write(&value);
    if (result != KERN_SUCCESS) {
        fprintf(stderr, "Error write: %s\n", kr_msg(result));
        return;
    }
#endif
}

void smc_set_fan_speed(int id, int speed) {
    double maxSpeed = 0;
    char key[16];
    snprintf(key, sizeof(key), "F%dMx", id);
    if (get_value_double(key, &maxSpeed) && speed > (int)maxSpeed) {
        speed = (int)maxSpeed;
    }

#if defined(__arm64__) || defined(__aarch64__)
    char modeKey[16];
    fan_mode_key(id, modeKey, sizeof(modeKey));

    SMCVal_t mode = {0};
    strncpy(mode.key, modeKey, sizeof(mode.key) - 1);
    kern_return_t modeResult = smc_read(&mode);
    if (modeResult != KERN_SUCCESS) {
        fprintf(stderr, "Error read fan mode: %s\n", kr_msg(modeResult));
        return;
    }
    if (mode.bytes[0] != 1) {
        if (!unlock_fan_control(id)) {
            return;
        }
    }
#endif

    snprintf(key, sizeof(key), "F%dTg", id);
    SMCVal_t value = {0};
    strncpy(value.key, key, sizeof(value.key) - 1);

    kern_return_t result = smc_read(&value);
    if (result != KERN_SUCCESS) {
        fprintf(stderr, "Error read fan value: %s\n", kr_msg(result));
        return;
    }

    if (strcmp(value.dataType, "flt ") == 0) {
        float f = (float)speed;
        memcpy(value.bytes, &f, sizeof(float));
    } else if (strcmp(value.dataType, "fpe2") == 0) {
        value.bytes[0] = (uint8_t)(speed >> 6);
        value.bytes[1] = (uint8_t)((speed << 2) ^ ((speed >> 6) << 8));
        value.bytes[2] = 0;
        value.bytes[3] = 0;
    }

#if defined(__arm64__) || defined(__aarch64__)
    if (!write_with_retry(&value, 10, 50000)) {
        return;
    }
#else
    result = smc_write(&value);
    if (result != KERN_SUCCESS) {
        fprintf(stderr, "Error write: %s\n", kr_msg(result));
        return;
    }
#endif
}

static const char *fan_mode_label(int id) {
    char modeKey[16];
    fan_mode_key(id, modeKey, sizeof(modeKey));

    double modeValue = 0;
    if (!get_value_double(modeKey, &modeValue)) {
        return "unknown";
    }

    int mode = (int)modeValue;
    return (mode == 0 || mode == 3) ? "auto" : "manual";
}

void smc_show_fans(void) {
    double countRaw = 0;
    if (!get_value_double("FNum", &countRaw)) {
        printf("Error: unable to read FNum\n");
        return;
    }

    int count = (int)countRaw;
    for (int id = 0; id < count; id++) {
        char key[16];
        char name[64] = {0};
        double value = 0;

        printf("Fan #%d\n", id + 1);

        snprintf(key, sizeof(key), "F%dID", id);
        if (get_value_string(key, name, sizeof(name))) {
            printf("  name: %s\n", name);
        } else {
            printf("  name: Fan %d\n", id);
        }

        snprintf(key, sizeof(key), "F%dAc", id);
        printf("  current rpm: %d\n", get_value_double(key, &value) ? (int)value : -1);

        snprintf(key, sizeof(key), "F%dMn", id);
        printf("  minimum rpm: %d\n", get_value_double(key, &value) ? (int)value : -1);

        snprintf(key, sizeof(key), "F%dMx", id);
        printf("  maximum rpm: %d\n", get_value_double(key, &value) ? (int)value : -1);

        snprintf(key, sizeof(key), "F%dTg", id);
        printf("  target rpm:  %d\n", get_value_double(key, &value) ? (int)value : -1);

        printf("  mode: %s\n", fan_mode_label(id));
    }
}

bool smc_get_fan_count(int *count_out) {
    double countRaw = 0;
    if (!get_value_double("FNum", &countRaw)) {
        fprintf(stderr, "Error: unable to read FNum\n");
        return false;
    }

    int count = (int)countRaw;
    if (count <= 0) {
        fprintf(stderr, "Error: no fans detected\n");
        return false;
    }

    *count_out = count;
    return true;
}

bool smc_resolve_fan_target(int user_id, int fan_count, int *start, int *end) {
    if (user_id == 0) {
        *start = 0;
        *end = fan_count;
        return true;
    }

    if (user_id < 1 || user_id > fan_count) {
        return false;
    }

    *start = user_id - 1;
    *end = user_id;
    return true;
}

bool smc_percent_to_rpm(int internal_id, int percent, int *rpm_out) {
    char key[16];
    double minRaw = 0;
    double maxRaw = 0;

    snprintf(key, sizeof(key), "F%dMx", internal_id);
    if (!get_value_double(key, &maxRaw)) {
        return false;
    }

    snprintf(key, sizeof(key), "F%dMn", internal_id);
    if (!get_value_double(key, &minRaw)) {
        minRaw = 0;
    }

    if (maxRaw < minRaw) {
        double t = maxRaw;
        maxRaw = minRaw;
        minRaw = t;
    }

    double rpm = minRaw + (maxRaw - minRaw) * ((double)percent / 100.0);
    if (rpm < 0) {
        rpm = 0;
    }
    *rpm_out = (int)(rpm + 0.5);
    return true;
}

bool smc_parse_int(const char *s, int *out) {
    if (s == NULL || *s == '\0') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    long value = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || value < INT_MIN || value > INT_MAX) {
        return false;
    }
    *out = (int)value;
    return true;
}

KeyFilter smc_parse_key_filter(const char *arg) {
    if (arg == NULL) {
        return KEY_FILTER_INVALID;
    }
    if (strcmp(arg, "all") == 0) {
        return KEY_FILTER_ALL;
    }
    if (strcmp(arg, "temp") == 0) {
        return KEY_FILTER_TEMP;
    }
    if (strcmp(arg, "volt") == 0) {
        return KEY_FILTER_VOLT;
    }
    if (strcmp(arg, "power") == 0) {
        return KEY_FILTER_POWER;
    }
    if (strcmp(arg, "fan") == 0) {
        return KEY_FILTER_FAN;
    }
    return KEY_FILTER_INVALID;
}

static bool key_matches_filter(const char key[5], KeyFilter filter) {
    switch (filter) {
    case KEY_FILTER_ALL:
        return true;
    case KEY_FILTER_TEMP:
        return key[0] == 'T';
    case KEY_FILTER_VOLT:
        return key[0] == 'V';
    case KEY_FILTER_POWER:
        return key[0] == 'P';
    case KEY_FILTER_FAN:
        return key[0] == 'F';
    case KEY_FILTER_INVALID:
    default:
        return false;
    }
}

static bool read_key_by_index(uint32_t index, char out_key[5]) {
    SMCKeyData_t input = {0};
    SMCKeyData_t output = {0};

    input.data8 = SMC_CMD_READ_INDEX;
    input.data32 = index;

    kern_return_t result = smc_call(SMC_KERNEL_INDEX, &input, &output);
    if (result != KERN_SUCCESS) {
        return false;
    }

    key_to_str(output.key, out_key);
    return true;
}

static bool get_key_count(uint32_t *count_out) {
    double rawCount = 0;
    if (!get_value_double("#KEY", &rawCount)) {
        fprintf(stderr, "Error: unable to read #KEY\n");
        return false;
    }

    if (rawCount < 0 || rawCount > (double)UINT32_MAX) {
        fprintf(stderr, "Error: invalid #KEY value\n");
        return false;
    }

    *count_out = (uint32_t)rawCount;
    return true;
}

bool smc_list_keys(KeyFilter filter) {
    uint32_t keyCount = 0;
    if (!get_key_count(&keyCount)) {
        return false;
    }

    size_t matched = 0;
    for (uint32_t i = 0; i < keyCount; i++) {
        char key[5] = {0};
        if (!read_key_by_index(i, key)) {
            continue;
        }
        if (key_matches_filter(key, filter)) {
            matched++;
        }
    }

    printf("Found %zu keys\n\n", matched);

    for (uint32_t i = 0; i < keyCount; i++) {
        char key[5] = {0};
        if (!read_key_by_index(i, key) || !key_matches_filter(key, filter)) {
            continue;
        }

        double value = 0;
        bool ok = get_value_double(key, &value);
        printf("[%s]    %g\n", key, ok ? value : 0.0);
    }

    return true;
}

bool smc_write_key_fpe2(const char *key, int value) {
    SMCVal_t smcValue = {0};
    strncpy(smcValue.key, key, sizeof(smcValue.key) - 1);
    smcValue.dataSize = 2;
    smcValue.bytes[0] = (uint8_t)(value >> 6);
    smcValue.bytes[1] = (uint8_t)((value << 2) ^ ((value >> 6) << 8));

    kern_return_t result = smc_write(&smcValue);
    if (result != KERN_SUCCESS) {
        fprintf(stderr, "Error write(%s): %s\n", key, kr_msg(result));
        return false;
    }

    printf("Set %d on %s\n", value, key);
    return true;
}
