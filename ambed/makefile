CC=g++
CFLAGS=-c -std=c++11 -pthread
LDFLAGS=-std=c++11 -pthread
SOURCES=$(wildcard *.cpp)
OBJECTS=$(SOURCES:.cpp=.o)
CODEC2_SOURCES=$(wildcard codec2/*.cpp)
CODEC2_OBJECTS=$(CODEC2_SOURCES:.cpp=.o)
IMBE_SOURCES=$(wildcard imbe/*.cc)
IMBE_OBJECTS=$(IMBE_SOURCES:.cc=.o)
# TETRA ACELP codec: the ETSI EN 300 395-2 reference code in the reentrant
# packaging from github.com/outerplane/tetra-codec. ETSI-derived, so it is
# fetched at build time by octetra/fetch-octetra.sh and NOT committed.
OCTETRA_HEADERS=octetra/tetra-codec.h octetra/tetra-codec-impl.h
OCTETRA_SOURCES=octetra/tetra-codec.c octetra/tetra-codec-impl.c
OCTETRA_OBJECTS=$(OCTETRA_SOURCES:.c=.o)
EXECUTABLE=ambed

all: $(SOURCES) $(EXECUTABLE)

$(EXECUTABLE): $(OBJECTS) $(CODEC2_OBJECTS) $(IMBE_OBJECTS) $(OCTETRA_OBJECTS)
	$(CC) $(LDFLAGS) $(OBJECTS) $(CODEC2_OBJECTS) $(IMBE_OBJECTS) $(OCTETRA_OBJECTS) -lftd2xx -Wl,-rpath,/usr/local/lib -o $@

.cpp.o:
	$(CC) $(CFLAGS) $< -o $@

codec2/%.o: codec2/%.cpp
	$(CC) $(CFLAGS) $< -o $@

imbe/%.o: imbe/%.cc
	$(CC) $(CFLAGS) $< -o $@

# fetch the TETRA codec on first build (no-op once fetched and verified)
$(OCTETRA_SOURCES) $(OCTETRA_HEADERS):
	sh octetra/fetch-octetra.sh

# cacelpcodec.cpp includes octetra/tetra-codec.h
cacelpcodec.o: octetra/tetra-codec.h

octetra/%.o: octetra/%.c $(OCTETRA_HEADERS)
	gcc -c -O2 -std=c11 $< -o $@

clean:
	$(RM) $(EXECUTABLE) *.o codec2/*.o imbe/*.o octetra/*.o

install:
	mkdir -p /ambed
	cp $(EXECUTABLE) /ambed/
	cp ./run /ambed/
	test -f /ambed/ambed.ini || cp ./ambed.ini /ambed/
