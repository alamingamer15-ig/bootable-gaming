#include <stdint.h>
#include "ext2.hpp"
namespace {
constexpr uint16_t COM1=0x3F8;
static inline void outb(uint16_t p,uint8_t v){__asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p));}
static inline uint8_t inb(uint16_t p){uint8_t v;__asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p));return v;}
void serial_init(){outb(COM1+1,0);outb(COM1+3,0x80);outb(COM1,1);outb(COM1+1,0);outb(COM1+3,3);outb(COM1+2,0xC7);outb(COM1+4,0x0B);}
void serial_putc(char c){while(!(inb(COM1+5)&0x20))__asm__ volatile("pause");outb(COM1,uint8_t(c));}
void serial_write(const char*s){while(*s){if(*s=='\n')serial_putc('\r');serial_putc(*s++);}}
[[noreturn]] void halt(){for(;;)__asm__ volatile("cli; hlt");}
}
extern "C" [[noreturn]] void kernel_main(uint32_t magic,uint32_t info){
 serial_init();serial_write("\nGameLoader kernel entered.\nBoot protocol: Multiboot2\nArchitecture: x86_64 long mode\n");
 if(magic!=0x36D76289){serial_write("ERROR: invalid Multiboot2 boot magic.\n");halt();}(void)info;
 serial_write("Multiboot2 handoff validated.\nATA PIO: probing primary master...\n");
 if(!ext2::mount()){serial_write("EXT2_MOUNT_FAILED\n");halt();}serial_write("EXT2_MOUNT_OK\n");
 const char save[]="GAMELOADER_EXT2_WRITE_OK";
 if(!ext2::write_file("/boot/gameloader/saves/write-test.dat",save,sizeof(save)-1)){serial_write("EXT2_WRITE_FAILED\n");halt();}
 serial_write("EXT2_WRITE_OK\n");char check[64];size_t bytes=0;
 if(!ext2::read_file("/boot/gameloader/saves/write-test.dat",check,sizeof(check),&bytes)){serial_write("EXT2_READBACK_FAILED\n");halt();}
 bool match=bytes==sizeof(save)-1;for(size_t i=0;i<bytes&&match;++i)if(check[i]!=save[i])match=false;
 if(!match){serial_write("EXT2_READBACK_MISMATCH\n");halt();}
 serial_write("EXT2_READBACK_OK\nGAMELOADER_KERNEL_OK\nGameLoader has control.\n");halt();
}