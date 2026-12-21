// test_sticks.cpp - runs the game's own grade stick function, from its exe, on an empty site in this process.
// The game is not started and no save is touched. Run it after a game update (tools\test_sticks.bat).
#include <windows.h>
#include <cstdio>
#include <cstdint>
#include <cmath>
#include <vector>
#include "../mod/src/sticks.h"
static uint8_t* B;
static LONG WINAPI V(EXCEPTION_POINTERS* e){ if(e->ExceptionRecord->ExceptionCode==0xC0000005){ printf("FAULT rva %llx addr %llx\n",(unsigned long long)((uint8_t*)e->ExceptionRecord->ExceptionAddress-B),(unsigned long long)e->ExceptionRecord->ExceptionInformation[1]);
 uint64_t* s=(uint64_t*)e->ContextRecord->Rsp; for(int i=0,k=0;i<200&&k<10;i++){ uint64_t d=s[i]-(uint64_t)B; if(d>0x1000&&d<0x1c10000){printf("   ret? %llx\n",(unsigned long long)d);k++;} } } return EXCEPTION_CONTINUE_SEARCH; }
static int bad; static void ok(bool b,const char*s){ printf("%s %s\n",b?"ok  ":"ERRO",s); bad+=!b; }
int main(){ setvbuf(stdout,0,_IONBF,0);
 B=(uint8_t*)LoadLibraryExA("C:\\Program Files (x86)\\Steam\\steamapps\\common\\Dirt Town\\dirttown.exe",0,DONT_RESOLVE_DLL_REFERENCES);
 if(!B){printf("load %lu\n",GetLastError());return 1;} printf("base %p\n",B); AddVectoredExceptionHandler(1,V);
 auto nt=(IMAGE_NT_HEADERS*)(B+((IMAGE_DOS_HEADER*)B)->e_lfanew); auto d=nt->OptionalHeader.DataDirectory[1]; int miss=0,got=0;
 for(auto i=(IMAGE_IMPORT_DESCRIPTOR*)(B+d.VirtualAddress);i->Name;i++){ const char*n=(char*)B+i->Name; HMODULE h=_stricmp(n,"steam_api64.dll")?LoadLibraryExA(n,0,LOAD_LIBRARY_SEARCH_SYSTEM32):0;
  auto o=(uint64_t*)(B+(i->OriginalFirstThunk?i->OriginalFirstThunk:i->FirstThunk)); auto t=(uint64_t*)(B+i->FirstThunk);
  for(;*o;o++,t++){ void*p=0; if(h) p=(*o>>63)?(void*)GetProcAddress(h,(char*)(*o&0xffff)):(void*)GetProcAddress(h,(char*)B+*o+2); DWORD q; VirtualProtect(t,8,PAGE_READWRITE,&q); *t=(uint64_t)p; p?got++:miss++; } }
 printf("imports %d, missing %d\n",got,miss);
 // per build: a routine to skip offline (rva, 0 = none), the stick spacing (site + this, float), the groups
 struct TB { const char* id; uint32_t skip, spacing, groups; } T[] = {
  { "25c710534b58", 0x19f1b10, 0x1a58, 0x1610 },
  { "8bc760ee0dcf", 0, 0x1a98, 0x1650 } };
 static MLApi ml{}; ml.version=5; ml.game=B; const TB* tb=0;
 for(auto& t:T){ ml.game_id=t.id; if(sticks::Init(&ml)){tb=&t;break;} }
 ok(tb!=0,"Init"); if(!tb) return 1; printf("build %s\n",tb->id);
 DWORD q; if(tb->skip){ VirtualProtect(B+tb->skip,1,PAGE_EXECUTE_READWRITE,&q); B[tb->skip]=0xC3; }
 uint8_t* m=(uint8_t*)VirtualAlloc(0,1<<22,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE); uintptr_t s=(uintptr_t)m; *(float*)(m+tb->spacing)=0.5f;
 for(int g=0;g<8;g++) *(uint32_t*)(m+tb->groups+32*g+4)=1;
 using namespace sticks; static Stick v[FULL]; bool road;
 ok(Read(s,1,v,&road)==0&&!road,"vazio");
 Edit e{}; e.group=1;e.op=MODE;e.road=1; ok(Apply(s,e),"modo estrada"); ok(Read(s,1,v,&road)==0&&road,"grupo virou estrada");
 int n=0; for(int i=0;i<256;i++){ Edit p{}; p.group=1;p.op=PLANT;p.road=1;p.x=100+i*5.f;p.z=200+i*.3f;p.mark=10+i*.05f; n+=Apply(s,p);} printf("plantadas %d\n",n);
 int r=Read(s,1,v,&road); bool same=r==256; for(int i=0;i<r;i++) same&=v[i].x==100+i*5.f&&v[i].z==200+i*.3f&&fabsf(v[i].mark-(10+i*.05f))<1e-3f; ok(same,"256 varas, posicao e altura certas");
 if(r>0) printf("primeira: %g %g marca %g base %g passos %d id %u; ultima marca %g id %u\n",v[0].x,v[0].z,v[0].mark,v[0].base,v[0].steps,v[0].id,v[r-1].mark,v[r-1].id);
 Edit p{}; p.group=1;p.op=PLANT;p.road=1;p.x=-500;p.z=-500;p.mark=1; ok(!Apply(s,p),"a 257a e recusada");
 p.group=2;p.x=100.1f;p.z=200; ok(!Apply(s,p),"perto demais, mesmo de outra cor, e recusada");
 int k=0; for(int i=0;i<r;i++){ Edit u{};u.group=1;u.op=PULL;u.id=v[i].id;k+=Apply(s,u);} ok(k==r&&r>0,"todas retiradas"); ok(Read(s,1,v,&road)==0,"grupo vazio de novo");
 Edit u{};u.group=1;u.op=PULL;u.id=7; ok(!Apply(s,u),"retirar o que nao existe e recusado");
 ok(Ready(),"nenhuma queda"); printf("%d erros\n",bad); return bad; }
