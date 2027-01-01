// The shaders that are remembered (drivers/vulkan/marks.h). On the computer: c++ -std=c++20 -pthread -o /tmp/marks tests/marks.cc && /tmp/marks
#include <cstdio>
#include <mutex>
#include <set>
#include <thread>
#include <vector>
#include "../drivers/vulkan/marks.h"
typedef Marks<char*,std::mutex> M;
static int bad; static void is(bool ok,const char*what){ if(!ok){ printf("wrong: %s\n",what); bad++; } }
static char*handle(unsigned i){ return (char*)0x7000000000ull+i*16ull; }
int main(){
  static M m; std::set<unsigned> want; srand(1);
  for(unsigned i=0;i<5000;i++){ is(m.add(handle(i)),"no room"); is(m.add(handle(i)),"twice"); want.insert(i); }
  is(m.n==5000,"counted twice");
  for(int round=0;round<2000000&&!bad;round++){ const unsigned i=(unsigned)rand()%9000; switch(rand()%3){ case 0:m.add(handle(i)); want.insert(i); break; case 1:m.drop(handle(i)); want.erase(i); break; default:is(m.has(handle(i))==(want.count(i)!=0),"forgotten, or still there"); } }
  is(m.n==(int)want.size(),"the number is off"); for(unsigned i=0;i<9000;i++){ is(m.has(handle(i))==(want.count(i)!=0),"the end"); m.drop(handle(i)); }
  is(!m.any(),"empty"); for(auto*p:m.all)is(!p,"something was left behind");
  std::vector<std::thread> t; for(unsigned k=0;k<8;k++)t.emplace_back([k]{ for(int r=0;r<200;r++){ for(unsigned i=0;i<300;i++)m.add(handle(k*300+i)); for(unsigned i=0;i<300;i++)if(!m.has(handle(k*300+i)))is(false,"lost between threads"); for(unsigned i=0;i<300;i++)m.drop(handle(k*300+i)); } });
  for(auto&x:t)x.join(); is(!m.any(),"empty after the threads");
  puts(bad?"FAILED":"marks: ok"); return bad!=0; }
