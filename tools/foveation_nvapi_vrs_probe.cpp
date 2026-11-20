// L1 foveation probe (docs/FOVEATED.md). Standalone, not in CMake: cl /EHsc foveation_nvapi_vrs_probe.cpp /link d3d11.lib. Function IDs from the public NVAPI interface table.
// L1 probe: does NVAPI report D3D11 variable pixel rate shading on this GPU/driver, and can an SRRV be created?
#include <windows.h>
#include <d3d11.h>
#include <cstdio>
#include <cstdint>
typedef void* (__cdecl *QI)(uint32_t);
typedef int (__cdecl *Init_t)();
struct Caps1 { uint32_t bits; uint32_t reserved[7]; };
typedef int (__cdecl *GetCaps_t)(IUnknown*, uint32_t, void*);
// NV_D3D11_SHADING_RATE_RESOURCE_VIEW_DESC_V1
struct SrrvDesc { uint32_t version; DXGI_FORMAT Format; uint32_t ViewDimension; uint32_t MipSlice; uint32_t FirstArraySlice; uint32_t ArraySize; };
typedef int (__cdecl *CreateSrrv_t)(ID3D11Device*, ID3D11Resource*, SrrvDesc*, void**);
int main(){
  HMODULE nv=LoadLibraryA("nvapi64.dll"); if(!nv){puts("nvapi64.dll missing");return 1;}
  QI q=(QI)GetProcAddress(nv,"nvapi_QueryInterface");
  int r=((Init_t)q(0x0150e828))(); printf("NvAPI_Initialize %d\n",r);
  ID3D11Device* dev; ID3D11DeviceContext* ctx; D3D_FEATURE_LEVEL fl;
  HRESULT hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&dev,&fl,&ctx);
  printf("D3D11CreateDevice 0x%08lx fl 0x%x\n",hr,fl); if(FAILED(hr)) return 1;
  Caps1 c{}; uint32_t ver=sizeof(Caps1)|(1u<<16);
  r=((GetCaps_t)q(0x52b1499a))(dev,ver,&c);
  printf("GetGraphicsCapabilities %d bits=0x%x exclusiveScissor=%u variablePixelRateShading=%u\n",r,c.bits,c.bits&1,(c.bits>>1)&1);
  // shading-rate surface for a 2560x1440 eye: 16x16 tiles -> 160x90 R8_UINT
  D3D11_TEXTURE2D_DESC td{160,90,1,1,DXGI_FORMAT_R8_UINT,{1,0},D3D11_USAGE_DEFAULT,0,0,0};
  ID3D11Texture2D* t; hr=dev->CreateTexture2D(&td,nullptr,&t); printf("SRI texture 0x%08lx\n",hr);
  SrrvDesc d{sizeof(SrrvDesc)|(1u<<16),DXGI_FORMAT_R8_UINT,4/*TEXTURE2D*/,0,0,1}; void* v=nullptr;
  r=((CreateSrrv_t)q(0x99ca2dff))(dev,t,&d,&v); printf("CreateShadingRateResourceView %d view=%p\n",r,v);
  return 0;}
