# Makefile for the reusable RTG library (libz3660_rtg.a)
#
# Compiles the Z3660 graphics core as a static library that can be linked
# with other projects (emulators: Copperline, Amiberry, WinUAE...).
#
# NOTE: for now dma_rtg.c and dma_acc.c depend on video.h/debug_console.h/main.h
# from the firmware, so the path to the firmware src is included. Full
# independence will be achieved once those dependencies are decoupled
# (see the z3660-rtg-library skill).

CROSS_COMPILE ?= arm-none-eabi-
CC      := $(CROSS_COMPILE)gcc
AS      := $(CROSS_COMPILE)gcc
AR      := $(CROSS_COMPILE)ar

ROOT    := $(abspath .)
SRCDIR  := $(ROOT)/..
LIBDIR  := $(ROOT)

# Include paths: this folder + wazp3d + the firmware src (pending dependencies)
W3D_INC := $(LIBDIR)/wazp3d
W3D_DRV_INC := $(LIBDIR)/warp3d_drv
INCLUDES:= -I$(LIBDIR) -I$(W3D_INC) -I$(W3D_DRV_INC) -I$(SRCDIR)

CFLAGS  := -mcpu=cortex-a9 -marm -mfpu=neon -mfloat-abi=hard -O3 -std=gnu99 \
           -ffunction-sections -fdata-sections -D__ARM_NEON__ -DW3D_DEBUG_DATA -DHEAP_TRACE -DUSERASTERIX \
           -MMD -MP -Wall -Wextra -g
ASFLAGS := $(CFLAGS)

# Library sources (RTG core + Soft3D + TinyGL)
C_SRCS := gfx.c dma_rtg.c dma_acc.c codec37.c codec47.c compression.c \
          rasterix/rix_cmd.c rasterix/rix_setup.c \
          font8.c font12.c font20.c font_functions.c \
          compression/audio/adpcm.c \
          audio_dsp.c \
          rtg_audio.c \
          rtg_services.c \
          rtg_reg_dispatch.c \
          mpg/pl_mpeg_impl.c mpg/pl_mpeg_convert.c \
          wazp3d/soft3d56.c wazp3d/soft3d_opengl.c wazp3d/soft3d_rasterix.c wazp3d/heap.c \
          warp3d_drv/w3d_engine.c warp3d_drv/w3d_bridge.c \
          wazp3d/warp3d.c \
          w3d_queue.c \
          wazp3d/tinygl/api.c wazp3d/tinygl/arrays.c wazp3d/tinygl/clear.c \
          wazp3d/tinygl/clip.c wazp3d/tinygl/error.c wazp3d/tinygl/get.c \
          wazp3d/tinygl/glu.c wazp3d/tinygl/image_util.c wazp3d/tinygl/init.c \
          wazp3d/tinygl/light.c wazp3d/tinygl/list.c wazp3d/tinygl/matrix.c \
          wazp3d/tinygl/memory.c wazp3d/tinygl/misc.c wazp3d/tinygl/msghandling.c \
          wazp3d/tinygl/ostinygl.c wazp3d/tinygl/select.c wazp3d/tinygl/specbuf.c \
          wazp3d/tinygl/texture.c wazp3d/tinygl/vertex.c wazp3d/tinygl/zbuffer.c \
          wazp3d/tinygl/zdither.c wazp3d/tinygl/zline.c wazp3d/tinygl/zmath.c \
          wazp3d/tinygl/ztriangle.c
S_SRCS := memcpy_neon.S

OBJS   := $(C_SRCS:.c=.o) $(S_SRCS:.S=.o)
DEPS   := $(OBJS:.o=.d)

LIB := libz3660_rtg.a

.PHONY: all clean

all: $(LIB)
	@echo "Generated: $(LIB)"

$(LIB): $(OBJS)
	@$(AR) rcs $@ $^

%.o: %.c
	@mkdir -p $(dir $@)
	@echo "Compiling libz3660_rtg $(notdir $<)"
	@$(CC) $(CFLAGS) $(INCLUDES) -c $< -o $@

%.o: %.S
	@mkdir -p $(dir $@)
	@echo "Compiling libz3660_rtg $(notdir $<)"
	@$(AS) $(ASFLAGS) $(INCLUDES) -c $< -o $@

clean:
	@echo "Cleaning libz3660_rtg build artifacts..."
	@rm -f $(LIB) $(OBJS) $(DEPS)

-include $(DEPS)
