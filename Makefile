CXX      := g++
CXXFLAGS := -std=c++17 -Wall -Wextra -O2 -IClass -Iutils -I/usr/include

# Compativel com x86_64 (PC) e ARM/aarch64 (Raspberry Pi 4)
LDFLAGS  := -liio -lpthread

TARGET   := sdr_app
SRCS     := gs_executioner.cpp \
            Class/SDR_handler.cpp \
            Class/BPSK_engine.cpp \
            Class/rrc_filter.cpp \
            utils/utils.cpp

OBJS     := gs_executioner.o \
            Class/SDR_handler.o \
            Class/BPSK_engine.o \
            Class/rrc_filter.o \
            utils/utils.o

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $(OBJS) $(LDFLAGS)

test_offline: Class/BPSK_engine.o Class/rrc_filter.o
	$(CXX) $(CXXFLAGS) -o tests/test_bpsk_offline tests/test_bpsk_offline.cpp Class/BPSK_engine.o Class/rrc_filter.o

test_loopback: Class/SDR_handler.o Class/BPSK_engine.o Class/rrc_filter.o utils/utils.o
	$(CXX) $(CXXFLAGS) -o tests/test_pluto_loopback tests/test_pluto_loopback.cpp Class/SDR_handler.o Class/BPSK_engine.o Class/rrc_filter.o utils/utils.o $(LDFLAGS)

%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

Class/%.o: Class/%.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

utils/%.o: utils/%.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

clean:
	rm -f $(TARGET) tests/test_bpsk_offline tests/test_pluto_loopback *.o Class/*.o utils/*.o

re: clean all

.PHONY: all clean re test_offline test_loopback
