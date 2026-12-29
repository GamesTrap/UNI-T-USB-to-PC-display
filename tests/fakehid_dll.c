/* Test stand-in for hid.dll + cfgmgr32.dll: presents a UT-D04 cable whose reports come from a named pipe. */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#ifndef DEV
#define DEV L"\\\\.\\pipe\\hid#vid_1a86&pid_e008#test"
#endif
#ifdef CM
__declspec(dllexport) DWORD WINAPI CM_Get_Device_Interface_List_SizeW(ULONG*n,GUID*g,WCHAR*d,ULONG f){*n=lstrlenW(DEV)+2;return 0;}
__declspec(dllexport) DWORD WINAPI CM_Get_Device_Interface_ListW(GUID*g,WCHAR*d,WCHAR*b,ULONG n,ULONG f){lstrcpyW(b,DEV);b[lstrlenW(DEV)+1]=0;return 0;}
#else
#include <hidsdi.h>
#define X __declspec(dllexport)
X void WINAPI HidD_GetHidGuid(GUID*g){memset(g,1,sizeof*g);}
X BOOLEAN WINAPI HidD_GetPreparsedData(HANDLE h,PHIDP_PREPARSED_DATA*p){*p=(void*)1;return 1;}
X BOOLEAN WINAPI HidD_FreePreparsedData(PHIDP_PREPARSED_DATA p){return 1;}
X NTSTATUS WINAPI HidP_GetCaps(PHIDP_PREPARSED_DATA p,PHIDP_CAPS c){memset(c,0,sizeof*c);c->InputReportByteLength=INLEN;c->FeatureReportByteLength=INLEN;c->OutputReportByteLength=INLEN;c->UsagePage=0xFFA0;return 0x110000;}
X BOOLEAN WINAPI HidD_SetNumInputBuffers(HANDLE h,ULONG n){return 1;}
X BOOLEAN WINAPI HidD_GetFeature(HANDLE h,void*b,ULONG n){memset(b,0x5A,n);return 1;}
X BOOLEAN WINAPI HidD_GetProductString(HANDLE h,void*b,ULONG n){lstrcpyW(b,L"WCH UART TO KB-MS");return 1;}
X BOOLEAN WINAPI HidD_SetFeature(HANDLE h,void*b,ULONG n){FILE*f=fopen("feature.log","a");for(ULONG i=0;i<n&&i<10;i++)fprintf(f,"%02x ",((BYTE*)b)[i]);fprintf(f,"len=%lu\n",n);fclose(f);return 1;}
#endif
