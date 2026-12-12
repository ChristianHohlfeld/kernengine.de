# mag_wext_guard (mag_wext_guard.c says why). Built by DKMS on mag; by hand: make KVER=$(uname -r)
obj-m := mag_wext_guard.o
KVER ?= $(shell uname -r)
KDIR ?= /lib/modules/$(KVER)/build
all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules
clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean
