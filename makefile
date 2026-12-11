# ----------------------------
# Makefile Options
# ----------------------------

NAME = CALCRAFT
# the shell icon (16 x 16): icons/grass.png, icons/ore.png or icons/wood.png
ICON = icons/grass.png
DESCRIPTION = "Minecraft for the TI84+ CE!"
COMPRESSED = YES

# zx7 compresses much faster than zx0, for development; zx0 makes a smaller program (releases)
COMPRESSED_MODE = zx7
ARCHIVED = YES

# only -Oz and -O2 are worth doing.
CFLAGS = -Wall -Wextra -Oz -ffast-math
CXXFLAGS = -Wall -Wextra -Oz -ffast-math

# The eZ80 has no executable-stack concept, so the linker's missing .note.GNU-stack warnings
# (from CEdev's own crt0.o and libraries) are meaningless here.
EXTRA_PRE_LDFLAGS = --no-warn-execstack
EXTRA_LDFLAGS = --no-warn-execstack

# Objects do not depend on compiler flags, so switching between make and make debug would link
# stale objects. obj/variant changes whenever the variant does, forcing a rebuild.
VARIANT := $(or $(filter debug,$(MAKECMDGOALS)),release)
ifeq ($(filter clean gfx version,$(MAKECMDGOALS)),)
$(shell mkdir -p obj && (test "$$(cat obj/variant 2>/dev/null)" = "$(VARIANT)" || echo "$(VARIANT)" > obj/variant))
DEPS = obj/variant
endif

# "make" also builds the test world, bin/WORLD.8xv (utils/make_world.py), which the program loads,
# and the large tutorial-style worlds (bin/TUTORIAL.8xv, ISLANDS.8xv, PLAINS.8xv)
.DEFAULT_GOAL := default

# ----------------------------

include $(shell cedev-config --makefile)

.PHONY: default world
default: $(BUILD) world

BIG_WORLDS = TUTORIAL ISLANDS PLAINS
world: $(BINDIR)/WORLD.8xv $(BIG_WORLDS:%=$(BINDIR)/%.8xv)
$(BINDIR)/WORLD.8xv: utils/make_world.py
	$(Q)mkdir -p $(BINDIR)
	$(Q)python3 utils/make_world.py $@
$(BINDIR)/%.8xv: utils/make_world.py
	$(Q)mkdir -p $(BINDIR)
	$(Q)python3 utils/make_world.py $@ --preset $(shell echo $* | tr A-Z a-z) --appvar $*

# the relocations of the routines that run from flash (src/flashcode.c, utils/gen_relocs.py)
obj/relocs.h: obj/src/project.S.o obj/src/fill.S.o obj/src/sort.S.o obj/src/occlude.S.o obj/src/ground.S.o utils/gen_relocs.py
	$(Q)python3 utils/gen_relocs.py --budget 8192 obj/src/project.S.o:_projectBody:_projectBodyEnd obj/src/fill.S.o:_fillBody:_fillBodyEnd obj/src/fill.S.o:_cursorBody:_cursorBodyEnd obj/src/sort.S.o:_sortBody:_sortBodyEnd obj/src/fill.S.o:_spansBody:_spansBodyEnd obj/src/occlude.S.o:_seenBody:_seenBodyEnd obj/src/occlude.S.o:_cullBody:_cullBodyEnd obj/src/ground.S.o:_groundBody:_groundBodyEnd obj/src/fill.S.o:_beginBody:_beginBodyEnd obj/src/fill.S.o:_seesBody:_seesBodyEnd $@ project obj/src/project.S.o .text._projectRecords \
		fill obj/src/fill.S.o .text._fillBoxes fillcur obj/src/fill.S.o .text._fillCursor:.text._fillBoxes \
		cur obj/src/fill.S.o .text._fillCursor fillin obj/src/fill.S.o .text._fillBoxes:.text._fillCursor \
		spans obj/src/fill.S.o .text._drawSpans:.text._fillCursor \
		spansself obj/src/fill.S.o .text._drawSpans curspans obj/src/fill.S.o .text._fillCursor:.text._drawSpans \
		seen obj/src/occlude.S.o .text._chunkSeen cull obj/src/occlude.S.o .text._cullLoop \
		ground obj/src/ground.S.o .text._groundQuads \
		begin obj/src/fill.S.o .text._fillBegin sees obj/src/fill.S.o .text._fillSees \
		sort obj/src/sort.S.o .text._sortRecords
obj/src/flashcode.c.bc obj/src/flashcode.c.s: obj/relocs.h
