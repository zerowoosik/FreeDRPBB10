LIST=CPU
USE_FREERDP?=1
ifeq ($(USE_FREERDP),1)
CPULIST=arm
endif
ifndef QRECURSE
QRECURSE=recurse.mk
ifdef QCONFIG
QRDIR=$(dir $(QCONFIG))
endif
endif
include $(QRDIR)$(QRECURSE)
