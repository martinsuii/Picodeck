# PicoPad custom app build
# ------------------------------------------------------------
# Usage (normally via build.sh):
#   make TARGET=app APP_CSRC="/path/to/MyApp/main.c" \
#        PICO_ROOT_PATH=../picolibsdk DEVICE=picopad10 DEVCLASS=picopad
#
# Output: ./app.bin (raw image linked at APP_SLOT_BASE) -> copied to the
# app folder as app.bin by build.sh.
# ------------------------------------------------------------

PICO_ROOT_PATH ?= ../picolibsdk
DEVICE         ?= picopad10
DEVCLASS       ?= picopad
TARGET         ?= app

# SDK runtime pieces we replace (radio-safe init, compact fatal screen).
CSRC += app_runtime.c
CSRC += app_api.c
CSRC += app_sandbox.c
CSRC += app_esp32_proto.c
CSRC += app_esp32.c
CSRC += qrcode.c
CSRC += $(APP_CSRC)
SRC  += $(APP_SRC)

# PicoLibSDK build system
include ${PICO_ROOT_PATH}/Makefile.inc

# Drop the boot3 loader (we are loaded by the launcher, not booted directly).
ASRC := $(filter-out %loader_picopad10.S,$(ASRC))
ASRC := $(filter-out %loader_picopad08.S,$(ASRC))
ASRC := $(filter-out %loader_picopad20.S,$(ASRC))
ASRC := $(filter-out %loader_picopadhstx.S,$(ASRC))
ASRC := $(filter-out %loader_picopadvga.S,$(ASRC))

# Our own RuntimeInit / RuntimeTerm / exit and FatalErrorMsg.
CSRC := $(filter-out %/sdk_runtime.c,$(CSRC))
CSRC := $(filter-out %/sdk_fatal.c,$(CSRC))

# App linker script (must be overridden after Makefile.inc, same reason as
# the launcher: LDFLAGS expanded its default -script= at include time).
LDSCRIPT := app.ld
LDFLAGS := $(patsubst -Wl$(strip ,)-script=%,-Wl$(strip ,)-script=$(LDSCRIPT),$(LDFLAGS))
# Filesystem policy wrappers (apps_sdk/app_sandbox.c).
LDFLAGS += -Wl,--wrap=FileOpen -Wl,--wrap=FileCreate -Wl,--wrap=FileDelete \
           -Wl,--wrap=DirCreate -Wl,--wrap=FileMove -Wl,--wrap=FindOpen \
           -Wl,--wrap=FileExist -Wl,--wrap=FileInfo -Wl,--wrap=GetFileSize \
           -Wl,--wrap=GetFileAttr -Wl,--wrap=SetFileAttr -Wl,--wrap=GetFileTime \
           -Wl,--wrap=GetFileDate -Wl,--wrap=SetFileTime -Wl,--wrap=SetFileDate \
           -Wl,--wrap=SetFileSize -Wl,--wrap=FileWrite -Wl,--wrap=FilePrintChar \
           -Wl,--wrap=FilePrintText -Wl,--wrap=FilePrintArg -Wl,--wrap=FilePrint \
           -Wl,--wrap=FileFlush -Wl,--wrap=FileClose -Wl,--wrap=SetDir \
           -Wl,--wrap=DiskFormat -Wl,--wrap=SetDiskLabel -Wl,--wrap=DiskUnmount
