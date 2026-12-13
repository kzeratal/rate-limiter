# make            build the library and tests
# make test       build and run the tests
# make bench      build the benchmark (./build/bench throughput | memory)
#
# Sanitizers:  make test SANITIZE=address,undefined
#              make test SANITIZE=thread
# Each SANITIZE value builds into its own directory.
#
# Needs GoogleTest installed (Debian/Ubuntu: apt install libgtest-dev).

CXXFLAGS ?= -O2 -g
CXXFLAGS += -std=c++17 -Wall -Wextra -Wpedantic -Werror -Isrc -MMD -MP
LDLIBS   += -pthread

comma := ,
ifneq ($(SANITIZE),)
  CXXFLAGS += -fsanitize=$(SANITIZE) -fno-omit-frame-pointer -fno-sanitize-recover=all
  LDFLAGS  += -fsanitize=$(SANITIZE)
  BUILD    ?= build-$(subst $(comma),-,$(SANITIZE))
endif
BUILD ?= build

LIB_OBJS  := $(patsubst %.cpp,$(BUILD)/obj/%.o,$(wildcard src/*/*.cpp))
TEST_OBJS := $(patsubst %.cpp,$(BUILD)/obj/%.o,$(wildcard tests/*.cpp))
BENCH_OBJS := $(BUILD)/obj/bench/bench.o

.PHONY: all test bench clean

all: $(BUILD)/ratelimit_tests

test: $(BUILD)/ratelimit_tests
	./$<

bench: $(BUILD)/bench

$(BUILD)/bench: $(BENCH_OBJS) $(BUILD)/libratelimit.a
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(BUILD)/libratelimit.a: $(LIB_OBJS)
	$(AR) rcs $@ $^

$(BUILD)/ratelimit_tests: $(TEST_OBJS) $(BUILD)/libratelimit.a
	$(CXX) $(LDFLAGS) $^ -lgtest -lgtest_main $(LDLIBS) -o $@

$(BUILD)/obj/%.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@

clean:
	rm -rf build build-*

-include $(LIB_OBJS:.o=.d) $(TEST_OBJS:.o=.d) $(BENCH_OBJS:.o=.d)
