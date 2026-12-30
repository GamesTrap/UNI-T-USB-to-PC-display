// Meters and cables the program handles; shown by Help > Supported Uni-T devices in the Windows and Linux builds.
#pragma once
static const wchar_t DEVICES_TEXT[] =
    L"Meters\n"
    L"  UNI-T UT61E   (ES51922 protocol)\n"
    L"  UNI-T UT161E   (newer protocol, as the UT61E+; confirmed on Linux with the included USB cable)\n"
    L"  UNI-T UT61E+   (newer protocol)\n"
    L"\n"
    L"Cables\n"
    L"  WCH CH9325 / Hoitek HE2325U   (USB 1a86:e008, 04fa:2490)\n"
    L"  Silicon Labs CP2110   (USB 10c4:ea80)\n"
    L"  WCH CH9329   (USB 1a86:e429)\n"
#ifdef _WIN32
    L"  RS232 or USB serial adapter   (COM port, 19200 baud 7O1)\n";
#else
    L"  RS232 or USB serial adapter   (/dev/ttyUSB*, /dev/ttyACM*)\n";
#endif
