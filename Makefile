MODULE_NAME = session
C_CODE = main.c program.c window.c viewer.c input.c copy.c rects.c remote.c
ASM_CODE =
CLEAN =
ALL_TARGETS =

LDOPTS = $(STAGING)/lib/libvfs.a $(STAGING)/lib/libauth.a $(STAGING)/lib/libdraw.a
ALL_OBJS = $(STAGING)/lib/libvfs.a $(STAGING)/lib/libauth.a $(STAGING)/lib/libdraw.a

include $(BUILD_HELPERS)/Makefile.user
