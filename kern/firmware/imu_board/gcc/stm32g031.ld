/* STM32G031F8P6: 64 KiB flash, 8 KiB SRAM - the layout of the Keil project (MDK-ARM/imu_to_dxl.sct):
 * code and constants in flash, data in the first 6 KiB of SRAM, the stack in the top 2 KiB, no heap. */
MEMORY
{
  FLASH (rx)  : ORIGIN = 0x08000000, LENGTH = 64K
  RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 6K
  STACK (rw)  : ORIGIN = 0x20001800, LENGTH = 2K
}
_estack = ORIGIN(STACK) + LENGTH(STACK);
ENTRY(Reset_Handler)
SECTIONS
{
  .isr_vector : { KEEP(*(.isr_vector)) } > FLASH
  .text : { *(.text*) *(.rodata*) . = ALIGN(4); } > FLASH
  .ARM.exidx : { *(.ARM.exidx*) } > FLASH
  _sidata = LOADADDR(.data);
  .data : { _sdata = .; *(.data*) . = ALIGN(4); _edata = .; } > RAM AT > FLASH
  .bss (NOLOAD) : { _sbss = .; *(.bss*) *(COMMON) . = ALIGN(4); _ebss = .; } > RAM
  /* no heap (the Keil project's is 0 bytes): newlib's sbrk finds its start here and nothing after it */
  end = _ebss;
  _end = _ebss;
  /DISCARD/ : { *(.ARM.attributes) }
}
