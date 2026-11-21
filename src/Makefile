# =========================
# Compiler & Flags
# =========================
CXX      := g++
CXXWARN  := -Wall -Wextra -Wpedantic
STD      := -std=c++11

# 可用 make 或 make DEBUG=1 切換
DEBUG ?= 0
ifeq ($(DEBUG),1)
  CXXFLAGS := $(STD) -O0 -g $(CXXWARN) -fno-omit-frame-pointer \
              -MMD -MP
  LDFLAGS  :=
  # 若要 Sanitizers，打開下一行，且同時加到 LDFLAGS
  CXXFLAGS += -fsanitize=address,undefined
  LDFLAGS  += -fsanitize=address,undefined
else
  CXXFLAGS := $(STD) -O3 $(CXXWARN) -MMD -MP
  LDFLAGS  :=
endif

LIBS     :=

# =========================
# Output / Sources
# =========================
EXEC     := ../bin/hw3
SRCS     := main.cpp  Parser/Parser.cpp OutputWriter/OutputWriter.cpp Placer/SingleRowDP.cpp Placer/GlobalSwap.cpp
OBJS     := $(SRCS:.cpp=.o)
DEPS     := $(OBJS:.o=.d)

# =========================
# Default
# =========================
all: $(EXEC)

# Link
$(EXEC): $(OBJS)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS) $(LIBS)

# Compile
%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

# Clean
clean:
	$(RM) $(EXEC) $(OBJS) $(DEPS)

.PHONY: all clean
-include $(DEPS)
