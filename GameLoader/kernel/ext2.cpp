#include "ext2.hpp"
namespace {
constexpr uint16_t DATA=0x1F0, COUNT=0x1F2, LBA0=0x1F3, LBA1=0x1F4, LBA2=0x1F5, DRIVE=0x1F6, STATUS=0x1F7, COMMAND=0x1F7;
constexpr uint32_t SECTOR=512, MAGIC=0xEF53;
static uint32_t part_lba, block_size, bpg, ipg, inode_size=128, groups, gd_block;
static bool mounted;
alignas(16) static uint8_t sector_buf[512], block_buf[4096], indirect_buf[4096];
static inline void outb(uint16_t p,uint8_t v){__asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p));}
static inline uint8_t inb(uint16_t p){uint8_t v;__asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p));return v;}
static inline uint16_t inw(uint16_t p){uint16_t v;__asm__ volatile("inw %1,%0":"=a"(v):"Nd"(p));return v;}
static uint16_t u16(const uint8_t*p){return uint16_t(p[0])|(uint16_t(p[1])<<8);}
static uint32_t u32(const uint8_t*p){return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);}
static bool wait_ata(bool drq){for(uint32_t i=0;i<1000000;++i){uint8_t s=inb(STATUS);if(!s||(s&0x80))continue;if(s&0x21)return false;if(!drq||(s&8))return true;}return false;}
static bool read_sector(uint32_t lba,uint8_t*out){
 if(lba>=0x10000000U)return false;outb(DRIVE,uint8_t(0xE0|((lba>>24)&15)));
 for(volatile uint32_t d=0;d<1000;++d)__asm__ volatile("pause");
 outb(COUNT,1);outb(LBA0,uint8_t(lba));outb(LBA1,uint8_t(lba>>8));outb(LBA2,uint8_t(lba>>16));outb(COMMAND,0x20);
 if(!wait_ata(true))return false;
 for(uint32_t i=0;i<256;++i){uint16_t w=inw(DATA);out[i*2]=uint8_t(w);out[i*2+1]=uint8_t(w>>8);}
 return wait_ata(false);
}
static bool disk_read(uint64_t off,void*dst,size_t len){
 auto*out=static_cast<uint8_t*>(dst);while(len){if(off/512>=0x10000000ULL||!read_sector(uint32_t(off/512),sector_buf))return false;
 uint32_t in=uint32_t(off%512);size_t n=512-in;if(n>len)n=len;for(size_t i=0;i<n;++i)out[i]=sector_buf[in+i];
 out+=n;off+=n;len-=n;}return true;
}
static bool read_block(uint32_t b,uint8_t*out){return b&&block_size&&disk_read(uint64_t(part_lba)*512+uint64_t(b)*block_size,out,block_size);}
static bool read_inode(uint32_t ino,uint8_t*out){
 if(!ino||!ipg)return false;uint32_t g=(ino-1)/ipg,idx=(ino-1)%ipg;
 if(g>=groups||!read_block(gd_block+(g*32)/block_size,block_buf))return false;
 uint32_t table=u32(block_buf+(g*32)%block_size+8);if(!table)return false;
 return disk_read(uint64_t(part_lba)*512+uint64_t(table)*block_size+uint64_t(idx)*inode_size,out,inode_size);
}
static bool get_data_block(const uint8_t*ino,uint32_t logical,uint32_t*out){
 if(logical<12){*out=u32(ino+40+logical*4);return *out!=0;}
 logical-=12;uint32_t n=block_size/4;if(logical>=n)return false;
 uint32_t ind=u32(ino+88);if(!ind||!read_block(ind,indirect_buf))return false;
 *out=u32(indirect_buf+logical*4);return *out!=0;
}
static bool inode_read(const uint8_t*ino,uint32_t off,uint8_t*out,size_t len){
 while(len){uint32_t b;if(!get_data_block(ino,off/block_size,&b)||!read_block(b,block_buf))return false;
 uint32_t in=off%block_size;size_t n=block_size-in;if(n>len)n=len;
 for(size_t i=0;i<n;++i)out[i]=block_buf[in+i];out+=n;off+=uint32_t(n);len-=n;}return true;
}
static bool lookup(uint32_t dir,const char*name,size_t n,uint32_t*out){
 alignas(16) uint8_t ino[256],entry[256];if(!read_inode(dir,ino))return false;
 uint32_t size=u32(ino+4),off=0;
 while(off+8<=size){if(!inode_read(ino,off,entry,8))return false;uint32_t child=u32(entry);uint16_t rec=u16(entry+4);uint8_t namelen=entry[6];
 if(rec<8||(rec&3)||off+rec>size||namelen>rec-8)return false;
 if(child&&namelen==n){if(!inode_read(ino,off+8,entry+8,namelen))return false;bool same=true;
 for(size_t i=0;i<n;++i)if(entry[8+i]!=uint8_t(name[i]))same=false;if(same){*out=child;return true;}}
 off+=rec;}return false;
}
static bool resolve(const char*path,uint32_t*out){
 if(!path||path[0]!='/')return false;uint32_t current=2;size_t pos=1;
 while(path[pos]){while(path[pos]=='/')++pos;if(!path[pos])break;size_t start=pos;
 while(path[pos]&&path[pos]!='/')++pos;size_t n=pos-start;if(!n||n>255||!lookup(current,path+start,n,&current))return false;}
 *out=current;return true;
}
}
namespace ext2 {
bool mount(){
 mounted=false;uint8_t mbr[512];if(!read_sector(0,mbr)||mbr[510]!=0x55||mbr[511]!=0xAA)return false;part_lba=0;
 for(uint32_t i=0;i<4;++i){const uint8_t*e=mbr+446+i*16;if(e[4]==0x83){part_lba=u32(e+8);break;}}
 if(!part_lba)return false;uint8_t sb[1024];if(!disk_read(uint64_t(part_lba)*512+1024,sb,sizeof(sb))||u16(sb+56)!=MAGIC)return false;
 uint32_t log=u32(sb+24);if(log>2)return false;block_size=1024U<<log;bpg=u32(sb+32);ipg=u32(sb+40);
 uint32_t total=u32(sb+4);inode_size=u32(sb+76)?u16(sb+88):128;
 if(!bpg||!ipg||!total||inode_size<128||inode_size>256||(inode_size&3))return false;
 groups=(total+bpg-1)/bpg;gd_block=u32(sb+20)+1;mounted=true;return true;
}
bool read_file(const char*path,void*dst,size_t cap,size_t*done){
 if(done)*done=0;if(!mounted||!path||!dst)return false;uint32_t number;if(!resolve(path,&number))return false;
 alignas(16) uint8_t ino[256];if(!read_inode(number,ino)||(u16(ino)&0xF000)!=0x8000)return false;
 uint32_t size=u32(ino+4);if(size>cap)return false;if(size&&!inode_read(ino,0,static_cast<uint8_t*>(dst),size))return false;
 if(done)*done=size;return true;
}
}