OBJECTS = answer.o failure.o
ifeq ($(SYSTEM),windows)
EXE = .exe
RESOURCE = resource.res
export MSYS2_ARG_CONV_EXCL = /fo
SHARED = answer.dll
SHARED_FLAGS = -shared
else ifeq ($(SYSTEM),macos)
SHARED = libanswer.dylib
SHARED_FLAGS = -dynamiclib -install_name @rpath/$(SHARED)
RPATH = -Wl,-rpath,@executable_path
else
SHARED = libanswer.so
SHARED_FLAGS = -shared -Wl,-soname,$(SHARED)
RPATH = -Wl,-rpath,'$$ORIGIN'
LDLIBS = -lm -lpthread
endif
CXXFLAGS += -std=c++17
ifneq ($(SYSTEM),windows)
CFLAGS += -fPIC
CXXFLAGS += -fPIC
endif

all: main-static$(EXE) main-shared$(EXE)

%.o: $(SOURCE)/%.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

%.o: $(SOURCE)/%.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

%.res: $(SOURCE)/%.rc
	$(RC) /fo $@ $<

libcombined.a: $(OBJECTS)
	$(AR) rcs $@ $^

$(SHARED): $(OBJECTS)
	$(CXX) $(SHARED_FLAGS) $^ $(LDLIBS) -o $@

main-static$(EXE): main.o libcombined.a $(RESOURCE)
	$(CXX) main.o $(RESOURCE) -L. -lcombined $(LDLIBS) -o $@

main-shared$(EXE): main.o $(SHARED)
	$(CXX) main.o $(SHARED) $(RPATH) $(LDLIBS) -o $@

-include $(wildcard *.d)
