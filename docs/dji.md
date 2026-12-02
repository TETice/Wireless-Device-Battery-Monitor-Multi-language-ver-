# DJI Wireless Mic Rx (2CA3:4011)

Plug in the receiver, then choose **Enable DJI microphone battery readings** in the tray menu if Windows has no driver for interface 6. Approve the Windows administrator prompt. The helper selects the Microsoft WinUSB driver from the system driver store for the present USB child with hardware ID `USB\VID_2CA3&PID_4011&MI_06`. No custom certificate is installed. Interface 0 (HID) and interface 1 (audio) retain their original drivers.

Turn on a paired transmitter and refresh. Each connected transmitter with a valid reading appears separately as **DJI Mic TX1** or **TX2**. The taskbar shows a microphone icon and a whole percentage estimated from the seven-step gauge. Six bars display as 86%. The tooltip includes the original gauge. On this receiver, a live TX1 reported **6/7**; switching off the transmitters yielded an empty status report. The receiver itself does not get an invented battery entry. A second physical transmitter and charging transitions have not been tested locally.

The Windows driver opens bulk IN endpoint 0x86 during a battery scan, validates v2 status frames and closes the handle. It sends no configuration or recording commands. Fullscreen pause applies to this poll too.

Protocol references: [HaloBattery implementation notes](https://github.com/HeyOkay/HaloBattery/blob/main/docs/protocols.md#dji-mic-mini-2), [DJI Mic Control](https://github.com/ShadowBitBasher/DJI-Mic-Control), [Microsoft WinUSB documentation](https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/winusb-installation).
