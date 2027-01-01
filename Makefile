# SPDX-License-Identifier: GPL-3.0-or-later
SHELL := /bin/bash
.DELETE_ON_ERROR:
NAME := UFS1
ID := ufs1
B ?= $(if $(filter aggressive,$(PROFILE)),build/native,build)
PROFILE ?= portable
INCLUDES := -Iinclude -Imodule
WARN := -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers
# Production uses repository headers and the compiler's freestanding
# headers only. Hosted tools and test oracles keep their own include paths.
BUILTINS := $(shell $(CXX) -print-file-name=include)
FLAGS := -nostdinc -isystem "$(BUILTINS)" -std=c++20 $(WARN) $(INCLUDES) -ffreestanding -fcf-protection=none -mno-red-zone -fPIC -fno-stack-protector -fno-tree-loop-distribute-patterns -fno-builtin -fvisibility=hidden -fno-exceptions -fno-rtti -fno-asynchronous-unwind-tables -fno-unwind-tables
LINK := -shared -nostdlib -Wl,--version-script=module/v2-only.map,-z,defs,-z,now,-z,relro,-z,noexecstack,--gc-sections
ifeq ($(PROFILE),portable)
OPT := -O2 -march=x86-64 -mtune=generic
else ifeq ($(PROFILE),aggressive)
OPT := -O3 -march=native -mtune=native -flto=auto
else
$(error Unknown build profile)
endif
SO := $(B)/$(NAME).so
.PHONY: all check clean audit deb native-deb sanitise
all: $(SO)
$(B):
	mkdir -p $@
$(SO): $(wildcard src/*) module/v2-only.map include/infiltratr/filesystem_module_v2.h module/filesystem_partition_v2.h Makefile | $(B)
	$(CXX) $(FLAGS) $(OPT) $(LINK) src/provider.cpp -o "$@"
	strip --strip-unneeded "$@"
	@# Keep the provider identifier as non-loadable metadata.
	printf 'IFS-MODULE:ufs1:common2\0' > "$(B)/identity"
	objcopy --add-section .ifsmeta="$(B)/identity" --set-section-flags .ifsmeta=readonly "$@"
	readelf -p .ifsmeta "$@" | grep -F IFS-MODULE:ufs1:common2
	bash tests/check-single-driver.sh "$@"
$(B)/test_%: tests/test_%.c $(SO)
	$(CC) -std=c11 -O2 $(INCLUDES) "$<" $(if $(filter test_module test_probe,$(@F)),"$(abspath $(SO))") -ldl -o "$@"
clean:
	rm -rf build

.PHONY: benchmark exchange packages run
$(B)/test_contract: tests/test_contract.cpp tests/handles.hpp tests/credentials.hpp tests/freebsd-access.hpp tests/attribute-admin.hpp tests/flags-time.hpp tests/berkeley-orphan.hpp tests/berkeley-tail.hpp tests/berkeley-salvage.hpp tests/freebsd-salvage.hpp tests/snapshot-space.hpp tests/snapshot-transfer.hpp tests/link-capacity.hpp tests/berkeley-clear.hpp tests/selected-super.hpp tests/tunefs.hpp tests/freebsd-tuning.hpp tests/geometry.hpp tests/journal-tuning.hpp tests/resize.hpp tests/summary-growth.hpp tests/freebsd-placement.hpp tests/quotas.hpp tests/berkeley-limits.hpp tests/maintenance.hpp tests/host.hpp $(SO)
	$(CXX) -std=c++20 -O2 $(WARN) $(INCLUDES) "$<" -ldl -o "$@"
$(B)/historical: tests/historical.cpp tests/host.hpp $(SO)
	$(CXX) -std=c++20 -O2 $(WARN) $(INCLUDES) "$<" -ldl -o "$@"
$(B)/benchmark: tests/benchmark.cpp tests/host.hpp $(SO)
	$(CXX) -std=c++20 -O2 $(WARN) $(INCLUDES) "$<" -ldl -o "$@"
$(B)/abi: tests/common_v2_abi_audit.c $(SO)
	$(CC) -std=c11 -O2 $(INCLUDES) "$<" -ldl -o "$@"
audit: $(B)/abi
	bash tests/check-audit.sh
	sha256sum -c tools/contracts.sha256
	bash tests/check-single-driver.sh "$(SO)"
	"$(B)/abi" "$(abspath $(SO))"
ifeq ($(ID),ufs1)
MEDIA_TESTS := $(B)/test_format $(B)/test_module $(B)/historical
else
MEDIA_TESTS := $(B)/test_probe
endif
$(B)/nfs4: tests/nfs4.cpp tests/host.hpp $(SO)
	$(CXX) -std=c++20 -O2 $(WARN) $(INCLUDES) "$<" -ldl -o "$@"
check: $(B)/nfs4 audit $(B)/test_contract $(B)/test_lifecycle $(MEDIA_TESTS)
	for order in 1 2; do for sector in 512 4096; do $(B)/nfs4 "$(abspath $(SO))" $$order $$sector || exit 1; done; done
	bash tests/check.sh "$(B)" "$(NAME)"
	"$(B)/historical" "$(abspath $(SO))"
sanitise:
	bash tests/sanitise.sh "$(NAME)"
benchmark exchange: $(B)/benchmark
	@test -f "$(BASELINE)" || { echo 'Set BASELINE to the trusted release .so path' >&2; exit 2; }
	@"$(B)/benchmark" "$(abspath $(BASELINE))" "$(abspath $(SO))" "$(ID)" $(if $(filter exchange,$@),exchange)
deb: $(SO)
	sha256sum -c tools/contracts.sha256
	bash packaging/deb.sh "$(NAME)" "$(SO)" "$(PROFILE)" "$(OPT)"
native-deb:
	$(MAKE) B=build/native PROFILE=aggressive deb
run:
	bash packaging/source.sh "$(NAME)"
packages: deb native-deb $(B)/test_contract
	bash tests/packages.sh "$(NAME)"
