ifndef QCONFIG
QCONFIG=qconfig.mk
endif
include $(QCONFIG)

USEFILE=
NAME=FreeDRPBB10
USE_FREERDP?=1

# Extra include path for libfreetype and for target overrides and patches
EXTRA_INCVPATH+=$(QNX_TARGET)/usr/include/freetype2 \
	$(QNX_TARGET)/../target-override/usr/include

# Extra library search path for target overrides and patches
EXTRA_LIBVPATH+=$(QNX_TARGET)/../target-override/$(CPUVARDIR)/lib \
	$(QNX_TARGET)/../target-override/$(CPUVARDIR)/usr/lib

# FreeRDP integration.
#
# Build the real RDP client after installing QNX/BB10 ARM FreeRDP to a prefix.
# This standalone repo vendors a known-good BB10 ARM FreeRDP prefix under:
#   vendor/freerdp-bb10-prefix
# Override FREERDP_INSTALL only when testing a different FreeRDP build:
#   make FREERDP_INSTALL=/path/to/freerdp-qnx-prefix
#
# The expected include layout is the normal FreeRDP install layout:
#   $(FREERDP_INSTALL)/include/freerdp3/freerdp/...
#   $(FREERDP_INSTALL)/include/winpr3/winpr/...
ifeq ($(USE_FREERDP),1)
ifndef FREERDP_INSTALL
FREERDP_INSTALL=../../vendor/freerdp-bb10-prefix
endif
CCFLAGS+=-DWITH_FREERDP
EXTRA_INCVPATH+=$(FREERDP_INSTALL)/include/freerdp3 \
	$(FREERDP_INSTALL)/include/winpr3
EXTRA_LIBVPATH+=$(FREERDP_INSTALL)/lib \
	$(FREERDP_INSTALL)/lib/$(CPUVARDIR)
LDOPTS+=$(FREERDP_INSTALL)/lib/libfreerdp-client3.so \
	$(FREERDP_INSTALL)/lib/libfreerdp3.so \
	$(FREERDP_INSTALL)/lib/libwinpr3.so
LIBS+=ssl crypto z socket
endif

# Compiler options for enhanced security and recording the compiler options in release builds
CCFLAGS+=-Wc,-std=gnu99 -fstack-protector-strong -D_FORTIFY_SOURCE=2 \
	$(if $(filter g so shared,$(VARIANTS)),,-fPIE) \
	$(if $(filter g,$(VARIANTS)),,-frecord-gcc-switches) \
	-DUSING_GL20

# Linker options for enhanced security
LDFLAGS+=-Wl,-z,relro -Wl,-z,now $(if $(filter g so shared,$(VARIANTS)),,-pie)

# Add your required library names, here
LIBS+=bps screen EGL GLESv2 freetype png m

include $(MKFILES_ROOT)/qmacros.mk

# Suppress the _g suffix from the debug variant
BUILDNAME=$(IMAGE_PREF_$(BUILD_TYPE))$(NAME)$(IMAGE_SUFF_$(BUILD_TYPE))

include $(MKFILES_ROOT)/qtargets.mk

OPTIMIZE_TYPE_g=none
OPTIMIZE_TYPE=$(OPTIMIZE_TYPE_$(filter g, $(VARIANTS)))
