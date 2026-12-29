// Reads 12-char packets, prints "mode|text|unit|value|flags" or "ERR" (host build, for tests)
#include "../src/decoder.h"
#include <cstdio>
#include <iostream>
#include <clocale>
int main(){ setlocale(LC_ALL,"C.UTF-8"); std::string s;
 while(std::getline(std::cin,s)){ Reading r;
  if(s.size()!=12||!es51922::decode((const unsigned char*)s.data(),r)){puts("ERR");continue;}
  printf("%ls|%ls|%ls|%.6g|%d%d%d%d%d%d\n",r.mode.c_str(),r.text.c_str(),r.unit.c_str(),r.value,
   r.autoRange,r.hold,r.rel,r.maxHold,r.minHold,r.lowBattery);} }
