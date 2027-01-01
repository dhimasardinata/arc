CXX ?= g++
FLAGS = -std=c++20 -ffp-contract=off -Wall -Wextra -Werror -Iinclude
HEADERS = $(wildcard include/arc/*.hpp)
OUT = build
WEB = $(OUT)/web
WASM_CXX ?= zig c++ -target wasm32-freestanding
EXPORTS = source history trace run seek
BASELINE ?= bench/world-v1.csv
EXAMPLES = scenarios/greenhouse.arc scenarios/outage.arc
ASSETS = web/index.html web/style.css web/greenhouse.png web/icons.js web/app.js web/chart.js web/engine.js web/worker.js

.PHONY: all native web test check gpio bench compare sanitize serve
all: native web
native: $(OUT)/arc-lab
$(OUT)/arc-lab: src/main.cpp $(HEADERS) Makefile
	mkdir -p $(@D)
	$(CXX) $(FLAGS) -O3 $< -o $@

$(WEB)/arc.wasm: src/wasm.cpp Makefile $(HEADERS)
	mkdir -p $(@D)
	$(WASM_CXX) $(FLAGS) -O3 -fno-exceptions -fno-rtti -nostdlib \
	    -Wl,--strip-all -Wl,--no-entry -Wl,--export-memory \
	    $(foreach name,$(EXPORTS),-Wl,--export=$(name)) $< -o $@

# Keep arbitrary local projects and experiment exports out of the website.
web: $(WEB)/arc.wasm
	cp $(ASSETS) $(EXAMPLES) ../COPYING $(WEB)/
	cd .. && zip -q -FS lab/$(WEB)/source.zip COPYING LICENSE COMMERCIAL-LICENSE.md \
	    lab/Makefile lab/README.md lab/AUDIT.md lab/DESIGN.md lab/CONTINUE.md lab/progress.json \
	    $(addprefix lab/,$(HEADERS) $(EXAMPLES) $(ASSETS)) lab/src/*.cpp \
	    lab/tests/*.cpp lab/tests/browser.cjs lab/tests/parity.mjs \
	    lab/bench/*.cpp lab/bench/*.md lab/bench/compare.mjs lab/bench/world-*.csv lab/bench/queue-repeat.csv
serve: web
	python3 -m http.server 3000 --bind 127.0.0.1 --directory $(WEB)

$(OUT)/test-%: tests/%.cpp $(HEADERS) Makefile
	mkdir -p $(@D)
	$(CXX) $(FLAGS) -O2 -pthread $< -o $@
test: native $(OUT)/test-core $(OUT)/test-science
	$(OUT)/test-core
	$(OUT)/test-science
	$(OUT)/arc-lab --batch $(EXAMPLES)
sanitize:
	$(MAKE) OUT=build/san FLAGS="$(FLAGS) -g -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all" test
check: test web
	node tests/parity.mjs

gpio: $(OUT)/test-gpio
	$<
$(OUT)/test-gpio: tests/gpio.cpp $(HEADERS) ../components/arc/include/arc/sim.hpp Makefile
	mkdir -p $(@D)
	$(CXX) $(FLAGS) -std=gnu++23 -O2 -I../tests/host/stubs -I../components/arc/include $< -o $@

$(OUT)/bench-%: bench/%.cpp $(HEADERS) Makefile
	mkdir -p $(@D)
	$(CXX) $(FLAGS) -O3 $< -o $@
bench: $(OUT)/bench-queue $(OUT)/bench-world
	$(OUT)/bench-world
	$(OUT)/bench-queue
	$(OUT)/bench-queue --single
compare: $(OUT)/bench-world
	$< > $(OUT)/candidate.csv
	node bench/compare.mjs $(BASELINE) $(OUT)/candidate.csv
