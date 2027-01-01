// HPS: the blur that Huawei's GPU has built in, asked for with Vulkan calls of its own (VkImageEffectInfoHUAWEI inside a render pass). HarmonyOS draws its frosted glass only with it.
// Here the driver's front does it with four small shaders: shrink, blur across, blur down, colours. HarmonyOS asks how large the result shall be; a wide blur is small and enlarged by HarmonyOS itself.
#include "shrink.comp.5.h"
#include "across.comp.5.h"
#include "down.frag.5.h"
#include "all.vert.h"
#include "shrink.comp.3.h"
#include "across.comp.3.h"
#include "down.frag.3.h"
#include "sets.h"
// The high set keeps HPS away from DDGR's own descriptor sets. A650 only
// exposes sets 0..3. Keep the pipeline layout and all three shaders in sync.
static constexpr u32 hps_high=5,hps_low=3;
static constexpr u32 blur_set(u32 limit){ return limit>hps_high?hps_high:hps_low; }
static u32 set_limit(){
 static u32 limit;
 u32 v=__atomic_load_n(&limit,__ATOMIC_ACQUIRE);
 if(v)return v;
 VkPhysicalDevice pd; u32 count=1; VkResult r=I(vkEnumeratePhysicalDevices)(inst,&count,&pd);
 if((r!=VK_SUCCESS&&r!=VK_INCOMPLETE)||!count)return 0;
 VkPhysicalDeviceProperties props; I(vkGetPhysicalDeviceProperties)(pd,&props);
 v=props.limits.maxBoundDescriptorSets;
 __atomic_store_n(&limit,v,__ATOMIC_RELEASE);
 return v;
}
struct HpsInfo { u32 sType; const void*pNext; VkImageView src; u32 flip; VkRect2D from,to; float m[9]; }; struct HpsGauss { u32 sType; const void*pNext; float sigma; const u32*mask; const float*look; }; struct HpsSize { u32 sType; const void*pNext; float sigma; u32 more; VkRect2D from,to; VkImageView src; };
static_assert(offsetof(HpsInfo,from)==0x1c&&offsetof(HpsInfo,m)==0x3c&&offsetof(HpsSize,from)==0x18&&offsetof(HpsGauss,mask)==0x18);
enum { HPS_GAUSS=0x7fffffd2 };
API VkResult x_vkQueryHpsEffectTypeHUAWEI(VkDevice,u32*n,u32*o){ if(o&&*n)o[0]=HPS_GAUSS; *n=1; return VK_SUCCESS; }
static u32 small(u32 n,float sigma){ u32 s=1; while(sigma/s>=8&&s<32)s*=2; u32 r=(n+s-1)/s,least=n<8?n:8; r=r<least?least:r; return r?r:1; }
API void x_vkGetBlurImageSizeHUAWEI(VkDevice,const HpsSize*i,VkRect2D*o){ o->offset={0,0}; o->extent={small(i->to.extent.width,i->sigma),small(i->to.extent.height,i->sigma)}; }
// ---- what is known of the render passes, and of the pass each command buffer is in ----
struct Pass { VkRenderPass h; VkDevice d; VkSampleCountFlagBits samples; u32 colors; VkPipeline pipe; Pass*next; }; static Pass*passes[256]; static Lock passl; static u32 pslot(u64 h){ return (h>>4^h>>12)&255; }
static void pass_add(VkDevice d,VkRenderPass h,VkSampleCountFlagBits s,u32 n){ Pass*p=(Pass*)calloc(1,sizeof(Pass)); p->h=h; p->d=d; p->samples=s; p->colors=n<8?n:8; passl.lock(); p->next=passes[pslot((u64)h)]; passes[pslot((u64)h)]=p; passl.unlock(); }
API VkResult x_vkCreateRenderPass(VkDevice d,const VkRenderPassCreateInfo*c,const VkAllocationCallbacks*a,VkRenderPass*o){ VkResult r=D(vkCreateRenderPass)(d,c,a,o); if(!r&&c->pSubpasses[0].colorAttachmentCount&&c->pSubpasses[0].pColorAttachments[0].attachment!=VK_ATTACHMENT_UNUSED)pass_add(d,*o,c->pAttachments[c->pSubpasses[0].pColorAttachments[0].attachment].samples,c->pSubpasses[0].colorAttachmentCount); return r; }
API VkResult x_vkCreateRenderPass2(VkDevice d,const VkRenderPassCreateInfo2*c,const VkAllocationCallbacks*a,VkRenderPass*o){ VkResult r=D(vkCreateRenderPass2)(d,c,a,o); if(!r&&c->pSubpasses[0].colorAttachmentCount&&c->pSubpasses[0].pColorAttachments[0].attachment!=VK_ATTACHMENT_UNUSED)pass_add(d,*o,c->pAttachments[c->pSubpasses[0].pColorAttachments[0].attachment].samples,c->pSubpasses[0].colorAttachmentCount); return r; }
API void x_vkDestroyRenderPass(VkDevice d,VkRenderPass h,const VkAllocationCallbacks*a){ Pass*q=nullptr; passl.lock(); for(Pass**p=&passes[pslot((u64)h)];*p;p=&(*p)->next)if((*p)->h==h&&(*p)->d==d){ q=*p; *p=q->next; break; } passl.unlock(); if(q){ if(q->pipe)D(vkDestroyPipeline)(d,q->pipe,nullptr); free(q); } D(vkDestroyRenderPass)(d,h,a); }
// what a command buffer has set, to be put back after the blur. Slots are found by the buffer's address, eight are tried: several threads record at the same time, and a slot taken from another one would lose its blur (the background of a panel then missing for a picture)
struct Cmd { VkCommandBuffer c; VkRenderPassBeginInfo b; VkClearValue clear[8]; VkRenderPassAttachmentBeginInfo at; VkImageView views[8]; VkPipeline pipe; VkViewport vp; VkRect2D sc; bool has_vp,has_sc; int npush; struct { VkPipelineLayout l; VkShaderStageFlags f; u32 o,n; u8 v[64]; } push[12]; Binds<VkPipelineLayout,VkDescriptorSet> sets; }; static Cmd cmds[512];
static Cmd&cmd_of(VkCommandBuffer c){ u32 h=(u32)((u64)c>>4^(u64)c>>12); for(u32 i=0;i<8;i++){ Cmd&s=cmds[(h+i)&511]; if(__atomic_load_n(&s.c,__ATOMIC_ACQUIRE)==c)return s; }
 auto fresh=[&](Cmd&s)->Cmd&{ memset((char*)&s+sizeof s.c,0,sizeof s-sizeof s.c); return s; }; for(u32 i=0;i<8;i++){ Cmd&s=cmds[(h+i)&511]; VkCommandBuffer none=VK_NULL_HANDLE; if(__atomic_compare_exchange_n(&s.c,&none,c,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return fresh(s); }
 static u32 told; if(told++<5)LOG(5,"blur: no room for a command buffer"); Cmd&s=cmds[h&511]; __atomic_store_n(&s.c,c,__ATOMIC_RELEASE); return fresh(s); }
static void cmd_drop(VkCommandBuffer c){ u32 h=(u32)((u64)c>>4^(u64)c>>12); for(u32 i=0;i<8;i++){ Cmd&s=cmds[(h+i)&511]; if(__atomic_load_n(&s.c,__ATOMIC_ACQUIRE)==c)__atomic_store_n(&s.c,(VkCommandBuffer)VK_NULL_HANDLE,__ATOMIC_RELEASE); } }
static void cmd_begin(VkCommandBuffer c,const VkRenderPassBeginInfo*b){ Cmd&s=cmd_of(c); s.b=*b; s.b.pNext=nullptr; if(s.b.clearValueCount>8)s.b.clearValueCount=8; if(b->pClearValues)memcpy(s.clear,b->pClearValues,s.b.clearValueCount*sizeof(VkClearValue)); s.b.pClearValues=s.clear; if(auto*a=(const VkRenderPassAttachmentBeginInfo*)find(b->pNext,VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO))if(a->attachmentCount<=8){ s.at=*a; s.at.pNext=nullptr; memcpy(s.views,a->pAttachments,a->attachmentCount*sizeof(VkImageView)); s.at.pAttachments=s.views; s.b.pNext=&s.at; } }
API VkResult x_vkBeginCommandBuffer(VkCommandBuffer c,const VkCommandBufferBeginInfo*b){ cmd_drop(c); return D(vkBeginCommandBuffer)(c,b); }
API VkResult x_vkEndCommandBuffer(VkCommandBuffer c){ cmd_drop(c); return D(vkEndCommandBuffer)(c); }
API void x_vkCmdBeginRenderPass(VkCommandBuffer c,const VkRenderPassBeginInfo*b,VkSubpassContents s){ cmd_begin(c,b); D(vkCmdBeginRenderPass)(c,b,s); }
API void x_vkCmdBeginRenderPass2(VkCommandBuffer c,const VkRenderPassBeginInfo*b,const VkSubpassBeginInfo*s){ cmd_begin(c,b); D(vkCmdBeginRenderPass2)(c,b,s); }
API void x_vkCmdBindPipeline(VkCommandBuffer c,VkPipelineBindPoint p,VkPipeline o){ if(p==VK_PIPELINE_BIND_POINT_GRAPHICS)cmd_of(c).pipe=o; D(vkCmdBindPipeline)(c,p,o); }
API void x_vkCmdSetViewport(VkCommandBuffer c,u32 f,u32 n,const VkViewport*v){ if(!f&&n){ Cmd&s=cmd_of(c); s.vp=*v; s.has_vp=true; } D(vkCmdSetViewport)(c,f,n,v); }
API void x_vkCmdSetScissor(VkCommandBuffer c,u32 f,u32 n,const VkRect2D*v){ if(!f&&n){ Cmd&s=cmd_of(c); s.sc=*v; s.has_sc=true; } D(vkCmdSetScissor)(c,f,n,v); }
// the small values HarmonyOS' shaders are given, among them the size of the picture: told once per pass, and the blur's own go to the same place. Without putting them back all that is drawn after a blur in the same pass (the colour of a panel) lands beside the picture
API void x_vkCmdPushConstants(VkCommandBuffer c,VkPipelineLayout l,VkShaderStageFlags f,u32 o,u32 n,const void*v){ Cmd&s=cmd_of(c); for(u32 at=0;at<n;at+=64){ u32 k=n-at<64?n-at:64; int i=0; while(i<s.npush&&(s.push[i].o!=o+at||s.push[i].n!=k||s.push[i].f!=f))i++; if(i<s.npush){ for(int j=i;j+1<s.npush;j++)s.push[j]=s.push[j+1]; s.npush--; } else if(s.npush==12){ for(int j=0;j<11;j++)s.push[j]=s.push[j+1]; s.npush--; } auto&p=s.push[s.npush++]; p.l=l; p.f=f; p.o=o+at; p.n=k; memcpy(p.v,(const u8*)v+at,k); }
 D(vkCmdPushConstants)(c,l,f,o,n,v); }
// With hps_low the blur takes a set that HarmonyOS may have bound; of what Android's drivers do to the others nothing is known
API void x_vkCmdBindDescriptorSets(VkCommandBuffer c,VkPipelineBindPoint p,VkPipelineLayout l,u32 first,u32 n,const VkDescriptorSet*s,u32 noff,const u32*off){ if(p==VK_PIPELINE_BIND_POINT_GRAPHICS){ u32 lim=set_limit(); if(lim&&(android_vk||blur_set(lim)==hps_low))cmd_of(c).sets.add(l,first,n,s,noff,off); } D(vkCmdBindDescriptorSets)(c,p,l,first,n,s,noff,off); }
// ---- the blur ----
// Without push descriptors the pictures are named in sets of an ordinary kind, one after the other out of so many that the GPU has long finished with one when its turn comes again: a blur takes three
enum { RING=1536 };
struct Push { float from[4]; int size[2],taps[2]; float sigma[2],look[2],mask[4]; int at[2],flip; };
struct Blur { VkDevice d; u32 set_index; VkPhysicalDeviceMemoryProperties memory; bool ok; VkSampler smp; VkDescriptorSetLayout set,none; VkPipelineLayout lay; VkPipeline shrink,across; VkShaderModule vs,fs; VkDescriptorPool pool; VkDescriptorSet*ring; u32 at; struct Room { int tid; u32 w,h; VkImage img[2]; VkImageView view[2]; VkDeviceMemory mem[2]; } room[16]; Lock l; }; static Blur blurs[4]; static Lock blur_l;
static VkShaderModule module(VkDevice d,const u32*p,size_t n){ VkShaderModuleCreateInfo c={VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; c.codeSize=n; c.pCode=p; VkShaderModule m=VK_NULL_HANDLE; D(vkCreateShaderModule)(d,&c,nullptr,&m); return m; }
static VkPipeline compute(Blur&b,VkShaderModule m){ VkComputePipelineCreateInfo c={VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO}; c.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_COMPUTE_BIT,m,"main"}; c.layout=b.lay; VkPipeline p=VK_NULL_HANDLE; D(vkCreateComputePipelines)(b.d,VK_NULL_HANDLE,1,&c,nullptr,&p); D(vkDestroyShaderModule)(b.d,m,nullptr); return p; }
static bool blur_init(Blur&b){ VkDevice d=b.d;
 VkPhysicalDevice pd; u32 count=1; VkResult r=I(vkEnumeratePhysicalDevices)(inst,&count,&pd);
 if((r!=VK_SUCCESS&&r!=VK_INCOMPLETE)||!count)return false;
 u32 lim=set_limit();
 b.set_index=blur_set(lim);
 if(b.set_index>=lim)return false;
 I(vkGetPhysicalDeviceMemoryProperties)(pd,&b.memory);
 VkSamplerCreateInfo s={VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; s.magFilter=s.minFilter=VK_FILTER_LINEAR; s.addressModeU=s.addressModeV=s.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; D(vkCreateSampler)(d,&s,nullptr,&b.smp);
 VkDescriptorSetLayoutBinding bi[2]={{0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT|VK_SHADER_STAGE_FRAGMENT_BIT},{1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT}};
 VkDescriptorSetLayoutCreateInfo l={VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; D(vkCreateDescriptorSetLayout)(d,&l,nullptr,&b.none); if(!no_push)l.flags=VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR; l.bindingCount=2; l.pBindings=bi; D(vkCreateDescriptorSetLayout)(d,&l,nullptr,&b.set);
 VkDescriptorSetLayout sets[hps_high+1]; for(u32 j=0;j<b.set_index;j++)sets[j]=b.none; sets[b.set_index]=b.set;
 VkPushConstantRange pr={VK_SHADER_STAGE_COMPUTE_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(Push)}; VkPipelineLayoutCreateInfo pl={VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,nullptr,0,b.set_index+1,sets,1,&pr};
 if(D(vkCreatePipelineLayout)(d,&pl,nullptr,&b.lay))return false;
 auto shader=[&](const auto&high,const auto&low){ return b.set_index==hps_low?module(d,low,sizeof low):module(d,high,sizeof high); };
 b.shrink=compute(b,shader(sh_shrink_5,sh_shrink_3));
 b.across=compute(b,shader(sh_across_5,sh_across_3));
 b.vs=module(d,sh_all,sizeof sh_all); b.fs=shader(sh_down_5,sh_down_3);
 if(no_push){ VkDescriptorPoolSize z[2]={{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,RING},{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,RING}}; VkDescriptorPoolCreateInfo p={VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,nullptr,0,RING,2,z}; b.ring=(VkDescriptorSet*)calloc(RING,sizeof(VkDescriptorSet)); if(!b.ring||D(vkCreateDescriptorPool)(d,&p,nullptr,&b.pool))return false;
  VkDescriptorSetLayout same[64]; for(auto&x:same)x=b.set; for(u32 i=0;i<RING;i+=64){ VkDescriptorSetAllocateInfo a={VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,nullptr,b.pool,64,same}; if(D(vkAllocateDescriptorSets)(d,&a,b.ring+i))return false; } }
 return b.shrink&&b.across&&b.vs&&b.fs; }
// two pictures to work in, one pair for each thread that records: a thread's work goes to one queue, which does one blur after the other; two threads may use two queues at once. A pair that became too small is kept, the GPU may still be at it
static bool blur_room(Blur&d,Blur::Room&b,u32 w,u32 h){ if(w<=b.w&&h<=b.h)return true; w=((w>b.w?w:b.w)+63)&~63u; h=((h>b.h?h:b.h)+63)&~63u; const auto&mp=d.memory; VkImage im[2]={}; VkImageView v[2]={}; VkDeviceMemory m[2]={};
 auto fail=[&]{ for(int i=0;i<2;i++){ if(v[i])D(vkDestroyImageView)(d.d,v[i],nullptr); if(im[i])D(vkDestroyImage)(d.d,im[i],nullptr); if(m[i])D(vkFreeMemory)(d.d,m[i],nullptr); } return false; }; // nothing has used them yet
 for(int i=0;i<2;i++){ VkImageCreateInfo c={VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; c.imageType=VK_IMAGE_TYPE_2D; c.format=VK_FORMAT_R16G16B16A16_SFLOAT; c.extent={w,h,1}; c.mipLevels=c.arrayLayers=1; c.samples=VK_SAMPLE_COUNT_1_BIT; c.usage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_STORAGE_BIT; if(D(vkCreateImage)(d.d,&c,nullptr,&im[i])){ im[i]=VK_NULL_HANDLE; return fail(); } VkMemoryRequirements r; D(vkGetImageMemoryRequirements)(d.d,im[i],&r); u32 t=0; while(t<mp.memoryTypeCount&&!(r.memoryTypeBits>>t&1&&mp.memoryTypes[t].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))t++; if(t==mp.memoryTypeCount)return fail(); VkMemoryAllocateInfo a={VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,nullptr,r.size,t}; if(D(vkAllocateMemory)(d.d,&a,nullptr,&m[i])){ m[i]=VK_NULL_HANDLE; return fail(); } if(D(vkBindImageMemory)(d.d,im[i],m[i],0))return fail();
  VkImageViewCreateInfo vi={VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image=im[i]; vi.viewType=VK_IMAGE_VIEW_TYPE_2D; vi.format=c.format; vi.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}; if(D(vkCreateImageView)(d.d,&vi,nullptr,&v[i])){ v[i]=VK_NULL_HANDLE; return fail(); } }
 for(int i=0;i<2;i++)b.img[i]=im[i],b.view[i]=v[i],b.mem[i]=m[i]; b.w=w; b.h=h; return true; }
static Blur::Room*blur_mine(Blur&b){ int t=(int)gettid(); for(auto&r:b.room)if(r.tid==t)return &r; for(auto&r:b.room)if(!r.tid){ r.tid=t; return &r; } return &b.room[t&15]; }
static void blur_drop(VkDevice d,PFN_vkGetDeviceProcAddr g){
 auto dp=(PFN_vkDestroyPipeline)g(d,"vkDestroyPipeline");
 Pass*dead=nullptr; passl.lock();
 for(auto&h:passes)for(Pass**p=&h;*p;){ Pass*q=*p; if(q->d!=d){ p=&q->next; continue; } *p=q->next; q->next=dead; dead=q; }
 passl.unlock();
 while(dead){ Pass*q=dead; dead=q->next; if(q->pipe&&dp)dp(d,q->pipe,nullptr); free(q); }
 blur_l.lock(); Blur old={}; bool found=false; for(auto&x:blurs)if(x.d==d){ old=x; x={}; found=true; break; } blur_l.unlock();
 if(!found)return;
 auto ds=(PFN_vkDestroySampler)g(d,"vkDestroySampler");
 auto dl=(PFN_vkDestroyDescriptorSetLayout)g(d,"vkDestroyDescriptorSetLayout");
 auto dpl=(PFN_vkDestroyPipelineLayout)g(d,"vkDestroyPipelineLayout");
 auto dm=(PFN_vkDestroyShaderModule)g(d,"vkDestroyShaderModule");
 auto di=(PFN_vkDestroyImage)g(d,"vkDestroyImage");
 auto dv=(PFN_vkDestroyImageView)g(d,"vkDestroyImageView");
 auto df=(PFN_vkFreeMemory)g(d,"vkFreeMemory");
 for(auto&r:old.room)for(int i=0;i<2;i++){ if(r.view[i]&&dv)dv(d,r.view[i],nullptr); if(r.img[i]&&di)di(d,r.img[i],nullptr); if(r.mem[i]&&df)df(d,r.mem[i],nullptr); }
 if(old.shrink&&dp)dp(d,old.shrink,nullptr); if(old.across&&dp)dp(d,old.across,nullptr);
 if(old.vs&&dm)dm(d,old.vs,nullptr); if(old.fs&&dm)dm(d,old.fs,nullptr);
 if(old.pool)if(auto dq=(PFN_vkDestroyDescriptorPool)g(d,"vkDestroyDescriptorPool"))dq(d,old.pool,nullptr); free(old.ring);
 if(old.lay&&dpl)dpl(d,old.lay,nullptr); if(old.set&&dl)dl(d,old.set,nullptr); if(old.none&&dl)dl(d,old.none,nullptr); if(old.smp&&ds)ds(d,old.smp,nullptr); }
static VkPipeline blur_pipe(Blur&b,Pass&p){ if(p.pipe)return p.pipe; VkPipelineShaderStageCreateInfo st[2]={{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_VERTEX_BIT,b.vs,"main"},{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_FRAGMENT_BIT,b.fs,"main"}}; VkPipelineVertexInputStateCreateInfo vi={VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO}; VkPipelineInputAssemblyStateCreateInfo ia={VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,nullptr,0,VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
 VkPipelineViewportStateCreateInfo vp={VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,nullptr,0,1,nullptr,1,nullptr}; VkPipelineRasterizationStateCreateInfo rs={VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; rs.lineWidth=1; VkPipelineMultisampleStateCreateInfo ms={VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples=p.samples; VkPipelineDepthStencilStateCreateInfo ds={VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO}; VkPipelineColorBlendAttachmentState ba[8]={}; ba[0].colorWriteMask=15; VkPipelineColorBlendStateCreateInfo cb={VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; cb.attachmentCount=p.colors; cb.pAttachments=ba;
 VkDynamicState dy[2]={VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR}; VkPipelineDynamicStateCreateInfo di={VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,nullptr,0,2,dy}; VkGraphicsPipelineCreateInfo c={VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO}; c.stageCount=2; c.pStages=st; c.pVertexInputState=&vi; c.pInputAssemblyState=&ia; c.pViewportState=&vp; c.pRasterizationState=&rs; c.pMultisampleState=&ms; c.pDepthStencilState=&ds; c.pColorBlendState=&cb; c.pDynamicState=&di; c.layout=b.lay; c.renderPass=p.h; D(vkCreateGraphicsPipelines)(b.d,VK_NULL_HANDLE,1,&c,nullptr,&p.pipe); return p.pipe; }
static void barrier(VkCommandBuffer c,VkPipelineStageFlags from,VkAccessFlags fa,VkPipelineStageFlags to,VkAccessFlags ta,u32 n=0,const VkImageMemoryBarrier*im=nullptr){ VkMemoryBarrier m={VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,fa,ta}; D(vkCmdPipelineBarrier)(c,from,to,0,1,&m,0,nullptr,n,im); }
API void x_vkCmdDrawImageEffectHUAWEI(VkCommandBuffer c,const HpsInfo*i){ auto*g=(const HpsGauss*)find(i->pNext,HPS_GAUSS); Cmd&s=cmd_of(c); if(!g||!s.b.renderPass||!i->src||!i->to.extent.width||!i->to.extent.height)return;
 Pass*p; passl.lock(); for(p=passes[pslot((u64)s.b.renderPass)];p&&p->h!=s.b.renderPass;)p=p->next; passl.unlock(); if(!p){ LOG(6,"blur: unknown pass"); return; }
 blur_l.lock(); Blur*b=nullptr; for(auto&x:blurs)if(x.d==p->d){ b=&x; break; } if(!b)for(auto&x:blurs)if(!x.d){ b=&x; break; } if(b&&!b->d){ b->d=p->d; b->ok=blur_init(*b); LOG(5,"blur: %{public}s",b->ok?"ready":"no pipelines"); } u32 w=i->to.extent.width,h=i->to.extent.height; VkPipeline last=VK_NULL_HANDLE; Blur::Room*rm=nullptr; bool ok=b&&b->ok&&(rm=blur_mine(*b))&&blur_room(*b,*rm,w,h)&&(last=blur_pipe(*b,*p)); VkImage im[2]; VkImageView v[2]; if(ok)for(int k=0;k<2;k++)im[k]=rm->img[k],v[k]=rm->view[k]; blur_l.unlock(); if(!ok){ LOG(6,"blur: not possible"); return; }
 // a pass cannot compute: it is ended and begun again. HarmonyOS makes a picture of its own for every blur, nothing is in it yet
 Push u={}; float fw=i->from.extent.width,fh=i->from.extent.height; u.from[0]=i->from.offset.x; u.from[1]=i->from.offset.y; u.from[2]=fw; u.from[3]=fh; u.size[0]=w; u.size[1]=h; u.look[0]=g->look?g->look[0]:1; u.look[1]=g->look?g->look[1]:1; if(g->mask){ u32 m=*g->mask; for(int k=0;k<3;k++)u.mask[k]=(m>>(16-8*k)&255)/255.f; u.mask[3]=(m>>24)/255.f; } u.at[0]=i->to.offset.x; u.at[1]=i->to.offset.y; u.flip=i->flip;
 auto tap=[](float a,float b){ int n=(int)(a/b/2+.99f); return n<1?1:n>16?16:n; }; u.taps[0]=tap(fw,w); u.taps[1]=tap(fh,h);
 const VkShaderStageFlags both=VK_SHADER_STAGE_COMPUTE_BIT|VK_SHADER_STAGE_FRAGMENT_BIT; auto bind=[&](VkPipelineBindPoint at,VkImageView from,VkImageLayout fl,VkImageView to){ VkDescriptorImageInfo a={b->smp,from,fl},o={VK_NULL_HANDLE,to,VK_IMAGE_LAYOUT_GENERAL}; VkWriteDescriptorSet ws[2]={{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,VK_NULL_HANDLE,0,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&a},{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,VK_NULL_HANDLE,1,0,1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,&o}}; if(!no_push){ D(vkCmdPushDescriptorSetKHR)(c,at,b->lay,b->set_index,to?2:1,ws); return; } VkDescriptorSet s=b->ring[__atomic_fetch_add(&b->at,1,__ATOMIC_RELAXED)%RING]; ws[0].dstSet=ws[1].dstSet=s; D(vkUpdateDescriptorSets)(b->d,to?2:1,ws,0,nullptr); D(vkCmdBindDescriptorSets)(c,at,b->lay,b->set_index,1,&s,0,nullptr); };
 D(vkCmdEndRenderPass)(c); VkImageMemoryBarrier ib[2]; for(int k=0;k<2;k++)ib[k]={VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,nullptr,0,VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,im[k],{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
 barrier(c,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_ACCESS_MEMORY_WRITE_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,2,ib);
 D(vkCmdBindPipeline)(c,VK_PIPELINE_BIND_POINT_COMPUTE,b->shrink); bind(VK_PIPELINE_BIND_POINT_COMPUTE,i->src,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,v[0]); D(vkCmdPushConstants)(c,b->lay,both,0,sizeof u,&u); D(vkCmdDispatch)(c,(w+7)/8,(h+7)/8,1); barrier(c,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT);
 for(int k=0;k<2;k++){ float x=g->sigma*(k?h/fh:w/fw),y=x*x-.17f; u.sigma[k]=y>.04f?__builtin_sqrtf(y):.2f; int n=(int)(u.sigma[k]*2.8f+1); u.taps[k]=n>48?48:n; }
 D(vkCmdBindPipeline)(c,VK_PIPELINE_BIND_POINT_COMPUTE,b->across); bind(VK_PIPELINE_BIND_POINT_COMPUTE,v[0],VK_IMAGE_LAYOUT_GENERAL,v[1]); D(vkCmdPushConstants)(c,b->lay,both,0,sizeof u,&u); D(vkCmdDispatch)(c,(w+7)/8,(h+7)/8,1); barrier(c,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT);
 D(vkCmdBeginRenderPass)(c,&s.b,VK_SUBPASS_CONTENTS_INLINE); D(vkCmdBindPipeline)(c,VK_PIPELINE_BIND_POINT_GRAPHICS,last); VkViewport vp={(float)i->to.offset.x,(float)i->to.offset.y,(float)w,(float)h,0,1}; D(vkCmdSetViewport)(c,0,1,&vp); D(vkCmdSetScissor)(c,0,1,&i->to); bind(VK_PIPELINE_BIND_POINT_GRAPHICS,v[1],VK_IMAGE_LAYOUT_GENERAL,VK_NULL_HANDLE); D(vkCmdPushConstants)(c,b->lay,both,0,sizeof u,&u); D(vkCmdDraw)(c,3,1,0,0);
 if(s.has_vp)D(vkCmdSetViewport)(c,0,1,&s.vp); if(s.has_sc)D(vkCmdSetScissor)(c,0,1,&s.sc); for(int k=0;k<s.npush;k++){ auto&q=s.push[k]; D(vkCmdPushConstants)(c,q.l,q.f,q.o,q.n,q.v); } auto rebind=[&](const auto&q){ D(vkCmdBindDescriptorSets)(c,VK_PIPELINE_BIND_POINT_GRAPHICS,q.l,q.first,q.n,q.s,q.noff,q.off); }; if(android_vk)s.sets.all(rebind); else s.sets.again(b->set_index,rebind); if(s.pipe)D(vkCmdBindPipeline)(c,VK_PIPELINE_BIND_POINT_GRAPHICS,s.pipe);  }
