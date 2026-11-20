// L1 foveation probe (docs/FOVEATED.md). Standalone, not in CMake: cl /EHsc /I<openxr-sdk>include foveation_xr_ext_probe.cpp /link openxr_loader.lib
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include <windows.h>
#include <d3d11.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>
int main(){
  uint32_t n=0; xrEnumerateInstanceExtensionProperties(nullptr,0,&n,nullptr);
  std::vector<XrExtensionProperties> e(n,{XR_TYPE_EXTENSION_PROPERTIES});
  xrEnumerateInstanceExtensionProperties(nullptr,n,&n,e.data());
  bool gaze=false;
  for(auto&x:e){printf("EXT %s v%u\n",x.extensionName,x.extensionVersion); if(!strcmp(x.extensionName,"XR_EXT_eye_gaze_interaction"))gaze=true;}
  std::vector<const char*> en{"XR_KHR_D3D11_enable"}; if(gaze) en.push_back("XR_EXT_eye_gaze_interaction");
  XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO}; strcpy(ci.applicationInfo.applicationName,"RaptureVR ext probe");
  ci.applicationInfo.apiVersion=XR_MAKE_VERSION(1,0,0); ci.enabledExtensionCount=(uint32_t)en.size(); ci.enabledExtensionNames=en.data();
  XrInstance inst; XrResult r=xrCreateInstance(&ci,&inst); printf("createInstance %d\n",r); if(r) return 1;
  XrInstanceProperties ip{XR_TYPE_INSTANCE_PROPERTIES}; xrGetInstanceProperties(inst,&ip);
  printf("runtime %s %u.%u.%u\n",ip.runtimeName,XR_VERSION_MAJOR(ip.runtimeVersion),XR_VERSION_MINOR(ip.runtimeVersion),XR_VERSION_PATCH(ip.runtimeVersion));
  XrSystemGetInfo gi{XR_TYPE_SYSTEM_GET_INFO}; gi.formFactor=XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY; XrSystemId sys; r=xrGetSystem(inst,&gi,&sys); printf("getSystem %d\n",r);
  if(!r){
    XrSystemEyeGazeInteractionPropertiesEXT eg{XR_TYPE_SYSTEM_EYE_GAZE_INTERACTION_PROPERTIES_EXT};
    XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES}; if(gaze) sp.next=&eg; xrGetSystemProperties(inst,sys,&sp);
    printf("system %s vendor %u maxLayers %u supportsEyeGaze %d\n",sp.systemName,sp.vendorId,sp.graphicsProperties.maxLayerCount,gaze?(int)eg.supportsEyeGazeInteraction:-1);
    uint32_t vc=0; xrEnumerateViewConfigurations(inst,sys,0,&vc,nullptr); std::vector<XrViewConfigurationType> v(vc); xrEnumerateViewConfigurations(inst,sys,vc,&vc,v.data());
    for(auto t:v){ printf("viewConfig %d\n",(int)t); uint32_t c=0; xrEnumerateViewConfigurationViews(inst,sys,t,0,&c,nullptr); std::vector<XrViewConfigurationView> vv(c,{XR_TYPE_VIEW_CONFIGURATION_VIEW}); xrEnumerateViewConfigurationViews(inst,sys,t,c,&c,vv.data());
      for(auto&w:vv) printf("  view rec %ux%u max %ux%u\n",w.recommendedImageRectWidth,w.recommendedImageRectHeight,w.maxImageRectWidth,w.maxImageRectHeight);}
  }
  xrDestroyInstance(inst); return 0;}
