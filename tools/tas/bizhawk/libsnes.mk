# BizHawk's libsnes (bsnes v087 fork, waterbox/libsnes) as a libretro core (tools/tas/build-cores.sh).
# make -f libsnes.mk BIZ=<BizHawk checkout> LIBCO=<a libco dir> WRAP=<tools/tas/bizhawk>
L := $(BIZ)/waterbox/libsnes
S := $(L)/bsnes
SRCS := $(filter-out %libsnes_pwrap.cpp,$(shell sed -n 's#^\s*\$$(ROOT_DIR)/\(bsnes/[^ ]*\.cpp\).*#$(L)/\1#p' $(L)/Makefile | grep -v alt/cpu/cpu.cpp | grep -v ppu-performance | grep -v alt/smp/smp.cpp))
OBJS := $(patsubst $(L)/%.cpp,obj/%.o,$(SRCS)) obj/wrap/libretro_libsnes.o obj/libco.o
CXXFLAGS := -include cstdint -include cstddef -O2 -fPIC -DHOOKS -DPROFILE_COMPATIBILITY -DGAMEBOY -D_GNU_SOURCE -I$(LIBCO) -I$(S) -I$(S)/target-libsnes -I$(L)/../emulibc -std=gnu++17 -w -fno-threadsafe-statics -fvisibility=hidden
bizhawk_libsnes_libretro.so: $(OBJS)
	g++ -shared -o $@ $^ -Wl,--no-undefined
obj/%.o: $(L)/%.cpp
	@mkdir -p $(dir $@); g++ $(CXXFLAGS) -c $< -o $@
obj/wrap/libretro_libsnes.o: $(WRAP)/libretro_libsnes.cpp
	@mkdir -p $(dir $@); g++ $(CXXFLAGS) -fvisibility=default -c $< -o $@
obj/libco.o: $(LIBCO)/libco.c
	@mkdir -p obj; gcc -O2 -fPIC -I$(LIBCO) -c $< -o $@
