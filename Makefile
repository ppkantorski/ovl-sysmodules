#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)

# make / make nx: Switch 1. make ounce: Switch 2 (libounce, loaded by kaiHEN's
# nx-ovlloader). Add sdout for the zipped SD card layout, clean to clean.
# On Switch 2 a sysmodule is a kaiHEN plugin (/kaihen/plugins/<name>/<name>.nso), managed
# through HEN's homebrew session (libultrahand's module_funcs).
include ${TOPDIR}/libs/libultrahand/ultrahand_rules.mk

#---------------------------------------------------------------------------------
# TARGET is the name of the output
# BUILD is the directory where object files & intermediate files will be placed
# SOURCES is a list of directories containing source code
# DATA is a list of directories containing data files
# INCLUDES is a list of directories containing header files
# ROMFS is the directory containing data to be added to RomFS, relative to the Makefile (Optional)
#
# NO_ICON: if set to anything, do not use icon.
# NO_NACP: if set to anything, no .nacp file is generated.
# APP_TITLE is the name of the app stored in the .nacp file (Optional)
# APP_AUTHOR is the author of the app stored in the .nacp file (Optional)
# APP_VERSION is the version of the app stored in the .nacp file (Optional)
# APP_TITLEID is the titleID of the app stored in the .nacp file (Optional)
# ICON is the filename of the icon (.jpg), relative to the project folder.
#   If not set, it attempts to use one of the following (in this order):
#     - <Project name>.jpg
#     - icon.jpg
#     - <libnx folder>/default_icon.jpg
#
# CONFIG_JSON is the filename of the NPDM config file (.json), relative to the project folder.
#   If not set, it attempts to use one of the following (in this order):
#     - <Project name>.json
#     - config.json
#   If a JSON file is provided or autodetected, an ExeFS PFS0 (.nsp) is built instead
#   of a homebrew executable (.nro). This is intended to be used for sysmodules.
#   NACP building is skipped as well.
#---------------------------------------------------------------------------------
APP_TITLE	:=	Sysmodules
APP_VERSION	:=	1.5.4

TARGET		:=	ovlSysmodules
BUILD		:=	build
SOURCES		:=	source
DATA		:=	data
INCLUDES	:=  include

# This location should reflect where you place the libultrahand directory (lib can vary between projects).
include ${TOPDIR}/libs/libultrahand/ultrahand.mk


#ifeq ($(RELEASE),)
#	APP_VERSION	:=	$(APP_VERSION)-$(shell git describe --dirty --always)
#endif

NO_ICON		:=  1

#---------------------------------------------------------------------------------
# options for code generation
#---------------------------------------------------------------------------------
ARCH := -march=armv8-a+simd+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE

CFLAGS := -Wall -O3 -ffunction-sections -fdata-sections -flto -fuse-linker-plugin -fomit-frame-pointer -finline-small-functions \
            -fno-strict-aliasing -frename-registers -falign-functions=16 \
			$(ARCH) $(DEFINES)

CFLAGS += $(INCLUDE) -D__SWITCH__ -DAPP_VERSION="\"$(APP_VERSION)\"" -DVERSION="\"$(APP_VERSION)\"" -D_FORTIFY_SOURCE=2

# Enable appearance overriding
UI_OVERRIDE_PATH := /config/sys-modules/
CFLAGS += -DUI_OVERRIDE_PATH="\"$(UI_OVERRIDE_PATH)\""

# Exception wrap utilization (for smaller compilation size)
CFLAGS += -DUSE_EXCEPTION_WRAP=1

# Requires USE_EXCEPTION_WRAP and inclusion of exception_wrap.hpp in main
LDFLAGS += -Wl,-wrap,__cxa_throw \
           -Wl,-wrap,_Unwind_Resume \
           -Wl,-wrap,__gxx_personality_v0


CXXFLAGS := $(CFLAGS) -std=c++26 -Wno-dangling-else -ffast-math

ASFLAGS := $(ARCH)
LDFLAGS += -specs=$(DEVKITPRO)/libnx/switch.specs $(ARCH) -Wl,-Map,$(notdir $*.map)

LIBS := -lcurl -lz -lzzip -lmbedtls -lmbedx509 -lmbedcrypto -lnx

CXXFLAGS += -fno-exceptions -ffunction-sections -fdata-sections -fno-rtti
LDFLAGS += -Wl,--gc-sections -Wl,--as-needed

# For Ensuring Parallel LTRANS Jobs w/ GCC, make -j6
CXXFLAGS += -flto -fuse-linker-plugin -flto=6
LDFLAGS += -flto=6

# Switch 2: swaps ARCH, specs and -lnx for libounce's, and turns on the VI2 backend
include ${TOPDIR}/libs/libultrahand/ultrahand_switch2.mk


#---------------------------------------------------------------------------------
# list of directories containing libraries, this must be the top level containing
# include and lib
#---------------------------------------------------------------------------------
LIBDIRS	:= $(PORTLIBS) $(LIBNX)


# Copied into out/ next to the overlay (files:folder on the SD card)
OUT_FILES := lang/*.json:config/sys-modules/lang

#---------------------------------------------------------------------------------
# The build itself, and the nx / ounce / dist / sdout / clean targets
#---------------------------------------------------------------------------------
include ${TOPDIR}/libs/libultrahand/ultrahand_overlay.mk
