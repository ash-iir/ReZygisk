# Thin wrapper; tests/run.sh is the real build+run driver (needs only gcc).
.PHONY: all run asan clean
all: run
run:
	./run.sh
asan:
	SAN=1 ./run.sh
clean:
	rm -rf build
