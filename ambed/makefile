CC=g++
CFLAGS=-c -std=c++11 -pthread
LDFLAGS=-std=c++11 -pthread
SOURCES=$(wildcard *.cpp)
OBJECTS=$(SOURCES:.cpp=.o)
CODEC2_SOURCES=$(wildcard codec2/*.cpp)
CODEC2_OBJECTS=$(CODEC2_SOURCES:.cpp=.o)
IMBE_SOURCES=$(wildcard imbe/*.cc)
IMBE_OBJECTS=$(IMBE_SOURCES:.cc=.o)
# ETSI TETRA ACELP reference codec (C). -fcommon is required: the reference
# source uses pre-C99 tentative definitions of shared globals that modern GCC
# (-fno-common by default) would reject as multiple definitions at link.
TETRA_SOURCES=$(wildcard tetra/*.c)
TETRA_OBJECTS=$(TETRA_SOURCES:.c=.o)
EXECUTABLE=ambed

all: $(SOURCES) $(EXECUTABLE)

$(EXECUTABLE): $(OBJECTS) $(CODEC2_OBJECTS) $(IMBE_OBJECTS) $(TETRA_OBJECTS)
	$(CC) $(LDFLAGS) $(OBJECTS) $(CODEC2_OBJECTS) $(IMBE_OBJECTS) $(TETRA_OBJECTS) -lftd2xx -Wl,-rpath,/usr/local/lib -o $@

.cpp.o:
	$(CC) $(CFLAGS) $< -o $@

codec2/%.o: codec2/%.cpp
	$(CC) $(CFLAGS) $< -o $@

imbe/%.o: imbe/%.cc
	$(CC) $(CFLAGS) $< -o $@

tetra/%.o: tetra/%.c
	gcc -c -O2 -fcommon $< -o $@

clean:
	$(RM) $(EXECUTABLE) *.o codec2/*.o imbe/*.o tetra/*.o

install:
	mkdir -p /ambed
	cp $(EXECUTABLE) /ambed/
	cp ./run /ambed/
	test -f /ambed/ambed.ini || cp ./ambed.ini /ambed/
