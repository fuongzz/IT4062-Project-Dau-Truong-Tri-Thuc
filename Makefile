CC      ?= gcc
CFLAGS  = -std=gnu11 -Wall -Wextra -g

# libsodium: Ubuntu cài vào /usr nên không cần thêm đường dẫn.
# macOS cài bằng Homebrew vào /opt/homebrew, phải chỉ đường cho gcc.
SODIUM_PREFIX := $(shell brew --prefix libsodium 2>/dev/null)
ifneq ($(SODIUM_PREFIX),)
CFLAGS  += -I$(SODIUM_PREFIX)/include
LDFLAGS += -L$(SODIUM_PREFIX)/lib
endif

SERVER = src/server
CLIENT = src/client
TESTS  = tests/test_client tests/test_accounts tests/test_server
LOAD   = tests/test_load

all: $(SERVER) $(CLIENT)

$(SERVER): src/server.c src/accounts.h src/questions.h
	$(CC) $(CFLAGS) -o $@ src/server.c $(LDFLAGS) -lsodium

$(CLIENT): src/client.c
	$(CC) $(CFLAGS) -o $@ src/client.c

tests/test_client: tests/test_client.c src/client.c
	$(CC) $(CFLAGS) -o $@ $<

tests/test_accounts: tests/test_accounts.c src/accounts.h
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS) -lsodium

tests/test_server: tests/test_server.c src/server.c src/accounts.h src/questions.h
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS) -lsodium

test: $(TESTS)
	@for t in $(TESTS); do echo "===== $$t"; ./$$t || exit 1; done

$(LOAD): tests/test_load.c
	$(CC) $(CFLAGS) -O2 -o $@ $<

# Can server dang chay o mot thu muc rieng (co questions.txt), vd: cd ../load-run && ../<repo>/src/server
test-load: $(LOAD)
	./$(LOAD) setup 100
	./$(LOAD) round
	./$(LOAD) capacity 101
	./$(LOAD) slow
	./$(LOAD) partial

COV_DIR = build/coverage
COV_MIN = 90
GCOV   ?= gcov

coverage:
	rm -rf $(COV_DIR)
	mkdir -p $(COV_DIR)
	@for t in client accounts server; do \
		$(CC) $(CFLAGS) -O0 --coverage -o $(COV_DIR)/test_$$t tests/test_$$t.c $(LDFLAGS) -lsodium || exit 1; \
		./$(COV_DIR)/test_$$t > /dev/null || { echo "test_$$t KHONG DAT"; exit 1; }; \
		mkdir -p $(COV_DIR)/gcov_$$t; \
		$(GCOV) -p -o $(COV_DIR) $(COV_DIR)/test_$$t-test_$$t.gcda > /dev/null || exit 1; \
		mv ./*.gcov $(COV_DIR)/gcov_$$t/ || exit 1; \
	done
	@awk -F: -f tests/coverage.awk $(COV_DIR)/gcov_*/*.gcov > $(COV_DIR)/report.txt; s=$$?; cat $(COV_DIR)/report.txt; exit $$s

coverage-check: coverage
	@awk -F: -v min=$(COV_MIN) -f tests/coverage.awk $(COV_DIR)/gcov_*/*.gcov > $(COV_DIR)/check.txt; s=$$?; tail -n 1 $(COV_DIR)/check.txt; exit $$s

clean:
	rm -f $(SERVER) $(CLIENT) $(TESTS) $(LOAD)
	rm -rf src/*.dSYM tests/*.dSYM

.PHONY: all test test-load coverage coverage-check clean
