KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

obj-m += src/sbpipe.o

BUGGY_SRC := $(PWD)/src/sbpipe_buggy.c
BUGGY_DIR := /tmp/sbpipe_buggy_build

.PHONY: all clean test-bin buggy buggy-load buggy-unload

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -rf tests/bin $(BUGGY_DIR)

test-bin:
	mkdir -p tests/bin
	gcc -O2 -Wall -Wextra -pthread tests/sbpipe_test.c -o tests/bin/sbpipe_test

buggy:
	rm -rf $(BUGGY_DIR) && mkdir -p $(BUGGY_DIR)
	cp $(BUGGY_SRC) $(BUGGY_DIR)/sbpipe_buggy.c
	printf 'obj-m := sbpipe_buggy.o\nccflags-y := -Wall -Wextra\n' > $(BUGGY_DIR)/Kbuild
	$(MAKE) -C $(KDIR) M=$(BUGGY_DIR) CC=x86_64-linux-gnu-gcc modules

buggy-load: buggy
	-sudo rmmod sbpipe 2>/dev/null
	sudo insmod $(BUGGY_DIR)/sbpipe_buggy.ko

buggy-unload:
	-sudo rmmod sbpipe_buggy 2>/dev/null
	rm -rf $(BUGGY_DIR)
