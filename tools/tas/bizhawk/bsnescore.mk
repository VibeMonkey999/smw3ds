# BizHawk 2.9.1's bsnescore (BSNESv115+, waterbox/bsnescore) as a libretro core (tools/tas/build-cores.sh).
# make -f bsnescore.mk BIZ=<BizHawk 2.9.1 tree> LIBCO=<a libco dir> WRAP=<tools/tas/bizhawk>
S := $(BIZ)/waterbox/bsnescore
ALL := $(shell sed -n 's#^\s*\$$(ROOT_DIR)/\(bsnes/[^ ]*\.c[p]*\).*#\1#p' $(S)/Makefile)
CPPS := $(filter %.cpp,$(ALL))
CS := $(filter %.c,$(ALL))
OBJS := $(CPPS:%.cpp=obj/%.o) $(CS:%.c=obj/%.o) obj/wrap.o obj/libco.o obj/costub.o
CXXFLAGS := -include cstdint -include cstddef -include stdexcept -O2 -DNDEBUG -fPIC -std=c++17 -I$(S)/bsnes -I$(S)/../emulibc -I$(BIZ)/waterbox/libco -w -fno-threadsafe-statics -fno-strict-aliasing -fwrapv -fvisibility=hidden -DECL_EXPORT='extern "C" __attribute__((visibility("default")))'
CFLAGS := -O2 -DNDEBUG -fPIC -std=c11 -DGB_INTERNAL -DGB_DISABLE_DEBUGGER -DGB_DISABLE_CHEATS -DGB_DISABLE_TIMEKEEPING -DGB_DISABLE_REWIND -D_GNU_SOURCE -DGB_VERSION= -w -fvisibility=hidden
bizhawk_bsnes115_libretro.so: $(OBJS)
	g++ -shared -o $@ $^ -Wl,--no-undefined
obj/%.o: $(S)/%.cpp
	@mkdir -p $(dir $@); g++ $(CXXFLAGS) -c $< -o $@
obj/%.o: $(S)/%.c
	@mkdir -p $(dir $@); gcc $(CFLAGS) -c $< -o $@
obj/wrap.o: $(WRAP)/libretro_bsnescore.cpp
	@mkdir -p obj; g++ -O2 -fPIC -std=c++17 -I$(S)/bsnes -c $< -o $@
obj/libco.o: $(LIBCO)/libco.c
	@mkdir -p obj; gcc -O2 -fPIC -I$(LIBCO) -c $< -o $@
obj/costub.o: $(WRAP)/costub.c
	@mkdir -p obj; gcc -O2 -fPIC -c $< -o $@
