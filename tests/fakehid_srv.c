/* Pipe server: sends "packet" (12 chars, argv[1]) as CH9325 or CP2110 HID reports, 2/s, for argv[2] readings, argv[3]=cp for CP2110 */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
int main(int c,char**v){int cp=c>3;
 HANDLE h=CreateNamedPipeA(cp?"\\\\.\\pipe\\hid#vid_10c4&pid_ea80#test":"\\\\.\\pipe\\hid#vid_1a86&pid_e008#test",PIPE_ACCESS_DUPLEX,PIPE_TYPE_MESSAGE|PIPE_READMODE_MESSAGE,1,4096,4096,0,0);
 ConnectNamedPipe(h,0);DWORD n;char p[15];sprintf(p,"%.12s\r\n",v[1]);
 for(int k=atoi(v[2]);k--;){ for(int i=0;i<14;){BYTE r[64]={0};int len;
   if(cp){r[0]=5;len=14-i<5?14-i:5;r[0]=len;memcpy(r+1,p+i,len);WriteFile(h,r,64,&n,0);}
   else{len=1+(i%2);if(len>14-i)len=14-i;r[1]=0xF0+len;for(int j=0;j<len;j++){BYTE b=p[i+j];if(!(__builtin_popcount(b)&1))b|=0x80;r[2+j]=b;}WriteFile(h,r,9,&n,0);
        memset(r,0,9);r[1]=0xF0;if(!WriteFile(h,r,9,&n,0))return 1;}
   i+=len;}
  Sleep(400);} return 0;}
