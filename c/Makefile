CC := clang
CFLAGS := -std=c11 -Wall -Wextra -Wconversion -Wshadow -Wsign-conversion -Werror -O3 -pipe -flto=thin -fno-rtti -fstrict-aliasing
LDFLAGS := -fuse-ld=lld -Wl,--icf=all -Wl,-dead_strip -framework IOKit -framework CoreFoundation
TARGETS := smc fanctl
COMMON_OBJS := smc_core.o

.PHONY: all clean

all: $(TARGETS)

smc: smc_main.o $(COMMON_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

fanctl: fanctl.o $(COMMON_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

smc_core.o: smc_core.c smc_core.h
	$(CC) $(CFLAGS) -c -o $@ smc_core.c

smc_main.o: smc_main.c smc_core.h
	$(CC) $(CFLAGS) -c -o $@ smc_main.c

fanctl.o: fanctl.c smc_core.h
	$(CC) $(CFLAGS) -c -o $@ fanctl.c

clean:
	rm -f $(TARGETS) *.o
