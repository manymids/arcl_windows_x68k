# Unit tests for the portable MCP transport. Needs only a C compiler:
#   make -C windows/tests          (Linux, MSYS2/MinGW)
CC ?= gcc
CFLAGS ?= -std=c99 -Wall -Wextra -O1 -g
SRC := ../mcp_json.c ../mcp_server.c test_mcp_json.c
EXE := test_mcp_json$(if $(filter Windows_NT,$(OS)),.exe,)

all: run

$(EXE): $(SRC) ../mcp_json.h ../mcp_server.h
	$(CC) $(CFLAGS) -I.. -o $@ $(SRC) -lm

run: $(EXE)
	./$(EXE)

clean:
	rm -f $(EXE)

.PHONY: all run clean
