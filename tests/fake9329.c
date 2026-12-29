/* Pipe server standing in for the CH9329 cable (1A86:E429). argv[1]: es (UT61E packet), plus (answers polls only), junk, quiet */
#include <windows.h>
#include <stdio.h>
#include <string.h>
int main(int c,char**v){
 HANDLE h=CreateNamedPipeA("\\\\.\\pipe\\hid#vid_1a86&pid_e429#test",PIPE_ACCESS_DUPLEX,PIPE_TYPE_MESSAGE|PIPE_READMODE_MESSAGE,1,8192,8192,0,0);
 ConnectNamedPipe(h,0);DWORD n;
 for(int k=0;k<60;k++){BYTE r[65]={0};DWORD av=0;int send=1;
  while(PeekNamedPipe(h,0,0,0,&av,0)&&av){BYTE q[65];ReadFile(h,q,65,&n,0);printf("poll %lu: %02x %02x %02x\n",n,q[1],q[2],q[7]);fflush(stdout);send=2;}
  if(!strcmp(v[1],"es")){r[1]=14;memcpy(r+2,"112067;000:0\r\n",14);for(int i=2;i<16;i++)if(!(__builtin_popcount(r[i])&1))r[i]|=0x80;}
  else if(!strcmp(v[1],"plus")){if(send!=2)goto next;BYTE m[]={0xAB,0xCD,0x10,6,'1',' ','4','.','7','0','1','0',0,0,0,0,0};int s=0;for(int i=0;i<17;i++)s+=m[i];r[1]=19;memcpy(r+2,m,17);r[19]=s>>8;r[20]=s;}
  else if(!strcmp(v[1],"junk")){r[1]=9;memcpy(r+2,"\x80\xf8\x1c\x00\xe6\x78\x9f\x03\xe0",9);}
  else goto next;
  if(!WriteFile(h,r,65,&n,0))return 0;
  next: Sleep(!strcmp(v[1],"plus")?100:500);} return 0;}
