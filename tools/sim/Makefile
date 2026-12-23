# Host build of DeskYolk's UI for screenshots: make && ./build/sim (or ./shoot.sh).
FW      := ../../firmware
LVGL    ?= $(FW)/.pio/libdeps/cyd/lvgl
JSON    ?= $(FW)/.pio/libdeps/native/ArduinoJson/src
BUILD   := build

FW_SRC  := $(wildcard $(FW)/src/ui/*.cpp $(FW)/src/ui/widgets/*.cpp $(FW)/src/ui/fonts/*.c \
             $(FW)/src/pages/*.cpp $(FW)/src/pages/klipper/*.cpp $(FW)/lib/core/*.cpp) \
           $(FW)/src/debug/debug_tools.cpp $(FW)/src/hal/backlight.cpp \
           $(addprefix $(FW)/src/services/,env.cpp settings.cpp goal_timers.cpp bambu.cpp pc_ctl.cpp printers.cpp)
LV_SRC  := $(shell find $(LVGL)/src -name '*.c')
SRCS    := sim.cpp $(FW_SRC) $(LV_SRC)
OBJS    := $(patsubst %,$(BUILD)/%.o,$(subst ../,,$(SRCS)))

CPPFLAGS := -Istubs -I$(FW)/include -I$(FW)/src -I$(FW)/lib/core -I$(LVGL) -I$(LVGL)/src -I$(JSON) \
            -DLV_CONF_INCLUDE_SIMPLE -DDB_DEBUG_TOOLS -DDB_NATIVE -DDB_VERSION=\"0.3.0\"
CFLAGS   := -O1 -w -MMD -MP
CXXFLAGS := -O1 -w -MMD -MP -std=gnu++17 -include Arduino.h
LDFLAGS  := -Wl,--wrap=time -Wl,--wrap=settimeofday

$(BUILD)/sim: $(OBJS)
	$(CXX) $^ $(LDFLAGS) -o $@

$(BUILD)/%.c.o: ../../%.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@
$(BUILD)/%.cpp.o: ../../%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/sim.cpp.o: sim.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

clean:
	rm -rf $(BUILD)
.PHONY: clean
-include $(OBJS:.o=.d)
