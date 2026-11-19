# Workaround for an ESP-IDF v6.0.3 ESP32-S2 defect: the ROM USB descriptor
# pointer is left aimed at bootloader RAM that the app reuses as heap. See the
# comment at the top of usb_cdc_descr_fix.c.
#
# WHOLE_ARCHIVE: the file holds only an ESP_SYSTEM_INIT_FN, which nothing
# references by symbol, so a normal archive link would drop it.
idf_component_register(
    SRCS "usb_cdc_descr_fix.c"
    PRIV_REQUIRES esp_rom esp_system
    WHOLE_ARCHIVE)
