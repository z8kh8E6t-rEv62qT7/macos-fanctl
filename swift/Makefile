SWIFTC := swiftc
SWIFTFLAGS := -framework Foundation -framework IOKit
SOURCES := Sources/smc/main.swift Sources/smc/SMC.swift
TARGET := smc

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(SOURCES)
	$(SWIFTC) $(SOURCES) $(SWIFTFLAGS) -o $(TARGET)

clean:
	rm -f $(TARGET)
