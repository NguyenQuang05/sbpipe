obj-m += src/sbpipe.o

KDIR ?= /lib/modules/$(shell uname -r)/build
CC_KERNEL ?= x86_64-linux-gnu-gcc

EXTRA_CFLAGS += -Wall -Wextra -Werror

all:
	$(MAKE) -C $(KDIR) M=$(PWD) CC=$(CC_KERNEL) modules W=1

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
