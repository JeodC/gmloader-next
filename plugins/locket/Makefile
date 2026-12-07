ARCH      ?= aarch64-linux-gnu
CROSS     ?= ${ARCH}-
CXX       := ${CROSS}g++
STRIP     := ${CROSS}strip
DEBUG     ?= 0

ROOT      := $(realpath ../..)
BUILD_DIR := build/${ARCH}$(if $(filter 1,${DEBUG}),-debug,)
OUTPUT    := build$(if $(filter 1,${DEBUG}),/debug,)/liblocket.so

INCLUDES  := -I${ROOT}/gmloader -I${ROOT}/loader
CXXFLAGS  := -std=gnu++2a -Werror=return-type -O2 -fPIC -fvisibility=hidden ${INCLUDES}
LDFLAGS   := -shared -fPIC -Wl,-soname,liblocket.so
LIBS      := -ldl -lpthread
ifeq (${DEBUG},1)
CXXFLAGS  += -DDEBUG
LIBS      += -lrt
endif

OBJS      := ${BUILD_DIR}/builtins.o ${BUILD_DIR}/debug.o ${BUILD_DIR}/ops.o ${BUILD_DIR}/plugin_main.o \
             ${BUILD_DIR}/report.o ${BUILD_DIR}/rt64.o

.PHONY: all clean strip
all: ${OUTPUT}

${OUTPUT}: ${OBJS}
	@mkdir -p $(dir $@)
	${CXX} ${LDFLAGS} -o $@ ${OBJS} ${LIBS}

${BUILD_DIR}/%.o: src/%.cpp $(wildcard src/*.h)
	@mkdir -p $(dir $@)
	${CXX} ${CXXFLAGS} -c $< -o $@

strip: ${OUTPUT}
	${STRIP} --strip-unneeded ${OUTPUT}

clean:
	rm -rf build
