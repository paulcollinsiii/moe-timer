/* Re-point the ESP32-S2 ROM USB stack at a descriptor table the app owns.

   THE DEFECT (ESP-IDF v6.0.3, ESP32-S2, CONFIG_ESP_CONSOLE_USB_CDC). The ROM
   USB driver answers every host GET_DESCRIPTOR through one pointer,
   rom_usb_curr_desc (ROM static "s_curr_descr", 0x3ffffa54). Only the
   2nd-stage bootloader sets it, in bootloader_console_init(), and it points
   it at the BOOTLOADER's copy of s_acm_usb_descriptors_override. That copy
   lives in bootloader DRAM (0x3ffe6860 in our build), which the app later
   hands to the heap (heap starts at 0x3ffda1c0). The app's own
   esp_usb_console_init() never re-points it. Once a heap allocation lands
   on that address, the next string-descriptor request from the host makes
   the ROM read garbage and fault in the USB ISR.

   Seen on the Testing Timer's flash coredump, 2026-11-19: LoadProhibited,
   EXCVADDR 0x11, PC in ROM usb_get_descriptor, called from
   esp_usb_console_interrupt, while the host was asking for string
   descriptor 0 (wValue 0x0300). The table it read had string_count 5, but
   the real one has 4, so the bytes it read were not a descriptor table.
   Only a device with a USB host attached can hit it. A host enumerating
   after each wake is a race against the heap, so it fires occasionally.

   THE FIX. Call the same patch from the app. The app's copy of the table is
   `static const` (flash rodata) and its serial-number string is app .data,
   so neither can be reused as heap. The ROM's own callers of
   usb_set_current_descriptor() are the DFU handlers only, so nothing in
   IDF's console init undoes this.

   WHY THIS PRIORITY. CORE 109: after init_heap (100), which is what starts
   reusing bootloader RAM, and before the console VFS inits (110-113), which
   include init_vfs_usb_cdc_rom_console (113), which installs the app's USB
   interrupt. No USB ISR runs in the app before 113, so the pointer is already
   valid the first time the app can service a host request. 106-109 are
   unused in components/esp_system/system_init_fn.txt.

   WHY A COMPONENT, NOT main.c. It must run before app_main (heap allocation
   during startup can already overwrite the table), and the CLAUDE.md main.c
   rule keeps device calls out of main.c. Linked WHOLE_ARCHIVE: nothing
   references this object by symbol, so without it the linker would drop the
   init function.

   NO HOST TEST. The body is one ROM call behind a compile-time guard; the
   failure modes are "not linked" and "wrong stage/priority", and a host
   build can see neither. Check it on the firmware ELF instead:
     xtensa-esp32s2-elf-nm build/magtag_timer.elf | grep usb_cdc_descr_fix
   must list __esp_system_init_fn_usb_cdc_descr_fix_* and
   rom_usb_cdc_set_descriptor_patch.

   REMOVE once IDF re-points the descriptor in esp_usb_console_init().
   Calling the patch twice is harmless: it rewrites the same serial string
   and stores the same pointer. */

#include "sdkconfig.h"

#if CONFIG_IDF_TARGET_ESP32S2 && CONFIG_ESP_CONSOLE_USB_CDC

#include "esp32s2/rom/usb/usb_common.h"
#include "esp_err.h"
#include "esp_private/startup_internal.h"

ESP_SYSTEM_INIT_FN(usb_cdc_descr_fix, CORE, BIT(0), 109) {
    rom_usb_cdc_set_descriptor_patch();
    return ESP_OK;
}

#endif
