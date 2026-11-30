#
# wifi bt config
#

#
# BOARD_CONNECTIVITY_VENDOR:
# for broadcom, realteck wifi, bt
# Broadcom:
#           rk90x,
#           ap6xxx,
#           ap6xxx_gps,      #like ap6476
#           ap6xxx_nfc,      #like ap6441 & ap6493
#
# for mtk wifi, bt
# MediaTek: 
#           combo_mt66xx,
#           mt5931_6622,   
#
# for realtek wifi, bt & rda587x bt
# RealTek:    
#         
#           rtl81xx,         #only wifi
#           rtl8723as,       #like  rtl8723as sdio
#           rtl8723bs,       #like  rtl8723bs sdio
#           rtl8723au,       #like  rtl8723au usb
#           rtl8723bu,       #like  rtl8723bu usb
#           rda587x,         #like  rtl8188+rda587x
#           mt6622,          #like  rtl8188+mt6622 
#
# for Espressif wifi & Beken bt
# Espressif:
#           esp8089_bk3515,
#           esp8089,         #only wifi
#           mt6622,          #like esp8089+mt6622
#           rda587x,         #like esp8089+rda587x
#
# MediaTek_mt7601:
#	    mt7601           #only wifi
#           rda587x,         #like  rtl8188+rda587x
#           mt6622,          #like  rtl8188+mt6622 
#
BOARD_CONNECTIVITY_VENDOR := Broadcom
BOARD_CONNECTIVITY_MODULE := ap6xxx

# AP6256 (CYW43455) 固件路径覆盖
# wifi_bt_common.mk 默认指向 fw_bcm4329.bin，与 AP6256 不匹配
# device.mk 中已创建 fw_bcmdhd*.bin -> fw_bcm43455c0_ag*.bin 符号链接
WIFI_DRIVER_FW_PATH_STA := /vendor/etc/firmware/fw_bcmdhd.bin
WIFI_DRIVER_FW_PATH_P2P := /vendor/etc/firmware/fw_bcmdhd_p2p.bin
WIFI_DRIVER_FW_PATH_AP  := /vendor/etc/firmware/fw_bcmdhd_apsta.bin
