#include <stdio.h>
#include <unistd.h>
#include <stdint.h>
int csops(pid_t,unsigned,void*,size_t);
int main(void){uint32_t f=0;int r=csops(getpid(),0,&f,4);printf("csops %d flags %08x valid %d platform %d ad hoc %d\n",r,f,f&1,!!(f&0x4000000),!!(f&2));return 0;}
