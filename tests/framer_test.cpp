#include "../src/decoder.h"
#include <cassert>
#include <cstdio>
int main(){ es51922::Framer f; Reading r; int got=0;
 auto feed=[&](const std::string&s,bool par=false){for(unsigned char c:s){ if(par&&!(__builtin_popcount(c)&1))c|=0x80; got+=f.push(c,r);}};
 std::string p="112345;000:0\r\n";
 feed(p.substr(5)); assert(got==0);          // started mid-packet
 feed(p); assert(got==1&&r.text==L"12.345");
 feed(p,true); assert(got==2);               // odd parity bit left in
 feed(p.substr(0,4)+p.substr(6)); assert(got==2); // lost bytes
 feed("\xff\x01garbage garbage garbage"); feed(p); assert(got==3); /* noise before a packet */
 std::string q="\xAB\xCD\x10\x02" "1" " 24.040" + std::string("\0\0\0\0\0",5); // DC V; the leading blank is padding
 unsigned sum=0; for(unsigned char c:q) sum+=c; q+=(char)(sum>>8); q+=(char)sum; assert(q.size()==19);
 int g=got; feed(q); assert(got==g+1&&f.plus&&r.text==L"24.040"&&r.mode==L"DC VOLTAGE"&&r.unit==L"V"&&r.autoRange);
 q[18]^=1; feed(q); assert(got==g+1); // bad checksum
 feed(p); assert(got==g+2&&!f.plus); puts("framer ok"); }
