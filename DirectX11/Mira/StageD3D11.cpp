#include "StageD3D11.h"
#include "SettingsFiles.h"
#include "StageVertices.h"
#include "motion/library.h"
#include "stage/faces.h"
#include <wrl/client.h>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <unordered_map>

namespace Mira {
namespace {
using Microsoft::WRL::ComPtr;
namespace stage=mira::stage;
// Unreal's Direct3D 11 back end rounds a buffer of constants up to a power of two: 256 bones of 48 bytes lie in 16 KiB.
constexpr UINT leastBytes=UINT(stage::tableBytes),mostBytes=16384;
constexpr UINT firstSlot=3;          // vs-cb3, vs-cb4
constexpr UINT objectSlot=2;         // vs-cb2 starts with the matrix that places the object
constexpr UINT mostFaceBytes=2048;   // 66 rows, rounded up like the others
constexpr uint32_t keepUploads=3;    // frames before the GPU is done with a buffer for certain

struct Upload {uint64_t id{};uint32_t frame{};ComPtr<ID3D11Buffer> buffer;};
struct Mapped {ID3D11Resource *resource{};void *game{};float *ours{};UINT bytes{};};
// Vertices on their way back from the graphics card, or the shape keys of a face.
struct Fetch {
    uint32_t mesh{};
    uint64_t face{};                       // the last buffer comes once a dancer shows `result`
    const void *result{};
    stage::FaceSource keys;
    size_t skip[2]{};                      // where the views of the shader begin
    ComPtr<ID3D11Buffer> buffers[3];       // positions, skin, indices, or the vertices of the keys, their moves, positions
    D3D11_MAPPED_SUBRESOURCE data[3]{};
    bool mapped[3]{};
    stage::Source source;
    std::shared_ptr<std::atomic<bool>> done=std::make_shared<std::atomic<bool>>(false);
    bool handed{};
    uint32_t age{};
};
struct Locate {uint32_t actor{};ComPtr<ID3D11Buffer> buffer;uint32_t age{};bool busy{};};

struct Host {
    std::unique_ptr<stage::Director> director;
    std::filesystem::path folder;
    ComPtr<ID3D11Device> device;
    uint32_t frame=1;
    // What the game has bound, and which of our tables stands in its place. The pointers are only compared.
    const void *slots[2]{};
    const void *object{};
    uint64_t standing[2]{};
    ComPtr<ID3D11Buffer> displaced[2];   // the game's own ones meanwhile. Only the context kept them, so they are held here
    bool changed=true,carries{};
    std::vector<Mapped> open;
    std::unordered_map<uint64_t,StageVertices> layouts;
    std::unordered_map<uint64_t,size_t> uploaded;
    std::vector<Upload> uploads;
    D3D11_BUFFER_DESC form{};
    std::vector<std::unique_ptr<Fetch>> fetches;
    std::vector<Locate> places;
    bool failed{};
    std::function<void(const std::string &)> log;
    std::vector<std::unique_ptr<float[]>> spare;
    DWORD thread{};

    stage::Faces faces;
    std::unordered_map<const void *,stage::FaceBlock> blocks;    // by buffer, as last written, while faces are watched
    std::vector<Upload> expressions;
    ComPtr<ID3D11Buffer> own;                                   // the game's block while ours is bound
};
// Never destroyed: its worker may run as long as the process.
Host &host() {static auto *h=new Host;return *h;}

// The size of a buffer of constants, 0 for everything else.
UINT constants(ID3D11Resource *resource) {
    D3D11_RESOURCE_DIMENSION kind;
    resource->GetType(&kind);
    if (kind!=D3D11_RESOURCE_DIMENSION_BUFFER) return 0;
    D3D11_BUFFER_DESC desc;
    static_cast<ID3D11Buffer *>(resource)->GetDesc(&desc);
    return desc.BindFlags&D3D11_BIND_CONSTANT_BUFFER?desc.ByteWidth:0;
}
bool holds_bones(UINT bytes) {return bytes>=leastBytes && bytes<=mostBytes;}
bool holds_face(UINT bytes) {return host().faces.watching() && bytes>=sizeof(stage::FaceBlock) && bytes<=mostFaceBytes;}
// Bones look like a turn, a size and a place. Other constants of this size do not.
bool bones(const float *rows) {
    const auto n=[&](int r) {return rows[r]*rows[r]+rows[r+1]*rows[r+1]+rows[r+2]*rows[r+2];};
    const float a=n(0),b=n(4),c=n(8);
    return a>.01f && a<100 && std::abs(a-b)<.3f*a && std::abs(a-c)<.3f*a && std::abs(rows[3])<5000 && std::abs(rows[7])<5000 && std::abs(rows[11])<5000 &&
        std::abs(rows[0]*rows[4]+rows[1]*rows[5]+rows[2]*rows[6])<.1f*a;
}
void store(const void *id,const void *rows) {
    auto &h=host();
    // The first bones may be hidden, which the game does by shrinking them to nothing.
    bool any=false;
    for (int i=0;i<16 && !any;++i) any=bones(static_cast<const float *>(rows)+12*i);
    if (!any) {
        h.director->cast().drop(id);
        return;
    }
    if (auto *to=h.director->cast().write(id)) {
        if (to!=rows) std::memcpy(to,rows,leastBytes);
        h.director->cast().written(id);
        h.changed=true;
    }
}

const StageVertices &layout(uint64_t id,const D3D11_INPUT_ELEMENT_DESC *elements,UINT count) {
    auto &layouts=host().layouts;
    if (const auto it=layouts.find(id);it!=layouts.end()) return it->second;
    return layouts.emplace(id,stage_vertices(elements,count)).first->second;
}

ComPtr<ID3D11Buffer> staging(ID3D11Device *device,UINT bytes) {
    const D3D11_BUFFER_DESC desc{bytes,D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0,0};
    ComPtr<ID3D11Buffer> b;
    device->CreateBuffer(&desc,nullptr,&b);
    return b;
}
bool fetch(ID3D11DeviceContext1 *context,uint32_t mesh,const StageVertices &l) {
    auto &h=host();
    ComPtr<ID3D11Device> device;
    context->GetDevice(&device);
    auto f=std::make_unique<Fetch>();
    f->mesh=mesh;
    ComPtr<ID3D11Buffer> from[3];
    UINT stride[2]{},offset[2]{};
    context->IAGetVertexBuffers(l.positionSlot,1,&from[0],&stride[0],&offset[0]);
    context->IAGetVertexBuffers(l.skinSlot,1,&from[1],&stride[1],&offset[1]);
    DXGI_FORMAT format{};
    UINT indexOffset{};
    context->IAGetIndexBuffer(&from[2],&format,&indexOffset);
    size_t bytes[3]{};
    for (int i=0;i<3;++i) {
        if (!from[i]) return false;
        D3D11_BUFFER_DESC desc;
        from[i]->GetDesc(&desc);
        if (desc.ByteWidth>256u<<20) return false;
        bytes[i]=desc.ByteWidth;
        if (!(f->buffers[i]=staging(device.Get(),desc.ByteWidth))) return false;
        context->CopyResource(f->buffers[i].Get(),from[i].Get());
    }
    auto &s=f->source;
    s.positionStride=stride[0];s.positionOffset=offset[0]+l.positionOffset;
    s.skinStride=stride[1];
    s.positionBytes=bytes[0];s.skinBytes=bytes[1];s.indexBytes=bytes[2];
    s.bones=l.bones;s.weights=l.weights;
    for (auto *list:{&s.bones,&s.weights}) for (auto &v:*list) v+=offset[1];
    s.wide=format==DXGI_FORMAT_R32_UINT;
    s.wideBones=l.wideBones;
    // The last vertex must not read past the end when the stream starts with an offset.
    if (offset[1] && s.skinBytes>s.skinStride) s.skinBytes-=s.skinStride;
    h.fetches.push_back(std::move(f));
    return true;
}
void locate(ID3D11DeviceContext1 *context,uint32_t actor) {
    auto &h=host();
    ComPtr<ID3D11Buffer> from;
    context->VSGetConstantBuffers(objectSlot,1,&from);
    if (!from) return;
    D3D11_BUFFER_DESC desc;
    from->GetDesc(&desc);
    if (desc.ByteWidth<64) return;
    Locate *l{};
    for (auto &p:h.places) if (!p.busy) {l=&p;break;}
    if (!l) {
        if (h.places.size()>=16) return;
        ComPtr<ID3D11Device> device;
        context->GetDevice(&device);
        h.places.push_back({});
        l=&h.places.back();
        if (!(l->buffer=staging(device.Get(),64))) {h.places.pop_back();return;}
    }
    const D3D11_BOX box{0,0,0,64,1,1};
    context->CopySubresourceRegion(l->buffer.Get(),0,0,0,0,from.Get(),0,&box);
    l->actor=actor;
    l->age=0;
    l->busy=true;
}
void poll(ID3D11DeviceContext1 *context) {
    auto &h=host();
    auto &cast=h.director->cast();
    for (auto &l:h.places) if (l.busy && ++l.age>1) {
        D3D11_MAPPED_SUBRESOURCE m;
        const auto result=context->Map(l.buffer.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
        if (result==DXGI_ERROR_WAS_STILL_DRAWING && l.age<60) continue;
        l.busy=false;
        if (FAILED(result)) continue;
        float world[16];
        std::memcpy(world,m.pData,sizeof world);
        context->Unmap(l.buffer.Get(),0);
        cast.place(l.actor,world);
    }
    struct Guard {
        std::shared_ptr<std::atomic<bool>> done;
        explicit Guard(std::shared_ptr<std::atomic<bool>> d):done(std::move(d)) {}
        Guard(Guard &&)=default;
        ~Guard() {if (done) *done=true;}
    };
    for (auto &f:h.fetches) if (!f->handed && ++f->age>1 && f->buffers[2]) {
        bool all=true;
        for (int i=0;i<3;++i) if (!f->mapped[i]) {
            f->mapped[i]=SUCCEEDED(context->Map(f->buffers[i].Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&f->data[i]));
            all=all && f->mapped[i];
        }
        if (!all) continue;
        // The worker reads the mapped memory. It is given back when it is done.
        f->handed=true;
        if (f->face) {
            auto s=f->keys;
            s.vertices=static_cast<const uint8_t *>(f->data[0].pData)+f->skip[0];
            s.moves=static_cast<const uint8_t *>(f->data[1].pData)+f->skip[1];
            s.positions=static_cast<const uint8_t *>(f->data[2].pData);
            h.faces.study(*h.director,f->face,[s,guard=std::make_shared<Guard>(Guard{f->done})] {return stage::decode(s);});
            continue;
        }
        auto s=f->source;
        s.positions=static_cast<const uint8_t *>(f->data[0].pData);
        s.skin=static_cast<const uint8_t *>(f->data[1].pData);
        s.indices=static_cast<const uint8_t *>(f->data[2].pData);
        cast.geometry(f->mesh,[s,guard=std::make_shared<Guard>(Guard{f->done})] {return stage::decode(s);});
    }
    std::erase_if(h.fetches,[&](const auto &f) {
        if (f->handed?!f->done->load():f->age<300) return false;
        for (int i=0;i<3;++i) if (f->mapped[i]) context->Unmap(f->buffers[i].Get(),0);
        if (f->face && !f->handed) h.faces.forget(f->face);
        return true;
    });
}

// What the keys of a face do lies in two buffers of the shader that adds them up. The vertices they move are those of
// the character who shows the result, which a later draw tells.
void look_at_face(ID3D11DeviceContext1 *context,uint64_t face,const stage::FaceBlock &block,const void *result) {
    auto &h=host();
    auto f=std::make_unique<Fetch>();
    f->face=face;
    f->result=result;
    f->keys.block=block;
    ComPtr<ID3D11ShaderResourceView> views[2];
    context->CSGetShaderResources(0,2,views[0].GetAddressOf());
    ComPtr<ID3D11Device> device;
    context->GetDevice(&device);
    for (int i=0;i<2;++i) {
        D3D11_SHADER_RESOURCE_VIEW_DESC view;
        ComPtr<ID3D11Resource> resource;
        if (!views[i]) return h.faces.forget(face);
        views[i]->GetDesc(&view);
        views[i]->GetResource(&resource);
        const auto format=view.Format;
        uint32_t size=0;
        if (!i) size=format==DXGI_FORMAT_R32_UINT || format==DXGI_FORMAT_R32_SINT?4:format==DXGI_FORMAT_R16_UINT?2:0;
        else size=format==DXGI_FORMAT_R16_FLOAT?2:format==DXGI_FORMAT_R32_FLOAT?4:0;
        ComPtr<ID3D11Buffer> from;
        D3D11_BUFFER_DESC desc;
        if (!size || view.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER || FAILED(resource.As(&from))) return h.faces.forget(face);
        from->GetDesc(&desc);
        const size_t skip=f->skip[i]=size_t(view.Buffer.FirstElement)*size;
        if (desc.ByteWidth>64u<<20 || skip>=desc.ByteWidth || !(f->buffers[i]=staging(device.Get(),desc.ByteWidth))) return h.faces.forget(face);
        context->CopyResource(f->buffers[i].Get(),from.Get());
        (i?f->keys.moveSize:f->keys.vertexSize)=size;
        (i?f->keys.moveBytes:f->keys.vertexBytes)=desc.ByteWidth-skip;
    }
    h.fetches.push_back(std::move(f));
}
// The positions of the character that reads this buffer as vertices.
void look_at_wearer(ID3D11DeviceContext1 *context,uint32_t actor,const void *result,const StageVertices &l) {
    auto &h=host();
    for (auto &f:h.fetches) {
        if (!f->face || f->buffers[2] || f->result!=result) continue;
        const auto rig=h.director->cast().shape(actor);
        ComPtr<ID3D11Buffer> from;
        UINT stride{},offset{};
        context->IAGetVertexBuffers(l.positionSlot,1,&from,&stride,&offset);
        const int head=rig?rig->find(mira::rig::role::head):-1;
        if (!from || head<0) continue;
        D3D11_BUFFER_DESC desc;
        from->GetDesc(&desc);
        ComPtr<ID3D11Device> device;
        context->GetDevice(&device);
        if (desc.ByteWidth>256u<<20 || !(f->buffers[2]=staging(device.Get(),desc.ByteWidth))) continue;
        context->CopyResource(f->buffers[2].Get(),from.Get());
        auto &k=f->keys;
        k.positionBytes=desc.ByteWidth;
        k.positionStride=stride;
        k.positionOffset=offset+l.positionOffset;
        k.right=rig->side();
        k.front=rig->front();
        k.head=rig->bones[size_t(head)].joint;
        f->age=0;
    }
}

// A buffer like the game's own ones, with one of our tables. Made through the wrapped device, so that scripts which
// recognise the game's bone buffers by their description recognise these.
ID3D11Buffer *upload(ID3D11DeviceContext1 *context,const stage::Swap &swap) {
    auto &h=host();
    if (const auto it=h.uploaded.find(swap.id);it!=h.uploaded.end()) {
        auto &u=h.uploads[it->second];
        u.frame=h.frame;
        return u.buffer.Get();
    }
    size_t at=h.uploads.size();
    for (size_t i=0;i<h.uploads.size();++i) if (h.uploads[i].frame+keepUploads<h.frame) {at=i;break;}
    if (at==h.uploads.size()) {
        ComPtr<ID3D11Buffer> b;
        if (!h.device || at>=1024 || FAILED(h.device->CreateBuffer(&h.form,nullptr,&b))) {
            h.failed=true;
            return nullptr;
        }
        h.uploads.push_back({0,0,std::move(b)});
    }
    auto &u=h.uploads[at];
    h.uploaded.erase(u.id);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(context->Map(u.buffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&m))) {h.failed=true;return nullptr;}
    std::memcpy(m.pData,swap.rows,leastBytes);
    if (h.form.ByteWidth>leastBytes) std::memset(static_cast<char *>(m.pData)+leastBytes,0,h.form.ByteWidth-leastBytes);
    context->Unmap(u.buffer.Get(),0);
    u.id=swap.id;
    u.frame=h.frame;
    h.uploaded[u.id]=at;
    return u.buffer.Get();
}
// The game keeps its own idea of what is bound and will not bind it again.
void restore(ID3D11DeviceContext1 *context) {
    auto &h=host();
    for (UINT i=0;i<2;++i) if (h.standing[i]) {
        context->VSSetConstantBuffers(firstSlot+i,1,h.displaced[i].GetAddressOf());
        h.displaced[i].Reset();
        h.standing[i]=0;
    }
}
}

void StageStart(const std::filesystem::path &folder,int (*key)(std::string_view),std::function<void(const std::string &)> log) {
    auto &h=host();
    if (h.director) return;
    h.log=log;
    h.folder=folder;
    h.director=std::make_unique<stage::Director>(folder,stage::make_soundtrack(),key,std::move(log));
    StageReload();
}
void StageReload() {
    auto &h=host();
    if (!h.director) return;
    h.director->reload();
    // Only now it is known which files there are.
    auto &outcome=SettingsFiles::Begin("stage");
    if (!h.director->settings().valid) {
        outcome.refuse("mira-stage.ini","it is not understood");
        outcome.problems.back().line=h.director->settings().line;
    }
    if (StageOn()) h.faces.load(h.director->performances(),h.log);
}
// The settings, and what tells that a performance came, went or has other files.
static std::vector<std::filesystem::path> stage_files() {
    namespace fs=std::filesystem;
    auto &h=host();
    if (!h.director) return {};
    std::vector<fs::path> out{h.folder/"mira-stage.ini"};
    if (!h.director->on()) return out;
    const auto root=h.director->performances();
    out.push_back(root);
    out.push_back(root/"faces.ini");
    out.push_back(h.folder/"mira-faces.ini");
    std::error_code error;
    for (fs::directory_iterator it(root,error),end;!error && it!=end && out.size()<2*mira::motion::maxSets;it.increment(error))
        if (it->is_directory(error)) {
            out.push_back(it->path());
            out.push_back(it->path()/"set.ini");
        }
    return out;
}
static const bool settingsKnown=SettingsFiles::Add("stage",stage_files,StageReload);
stage::Director *Stage() {return host().director.get();}

void StageFrame(ID3D11Device *device,ID3D11DeviceContext1 *context,float seconds,bool focused) {
    auto &h=host();
    if (!h.director) return;
    const bool want=h.director->on() && !h.failed;
    if (!want && !StageOn()) return;
    if (!want) {
        restore(context);
        if (h.failed) h.log("Stage: a buffer could not be made, the stage is off until the game restarts");
        h.director->tick(seconds,focused);
        // A buffer the game still writes to has to come back first.
        if (h.open.empty()) stageOn=false;
        return;
    }
    if (!StageOn()) {
        // What was bound before is unknown until the game binds it again, which it does for every frame.
        h.slots[0]=h.slots[1]=h.object=nullptr;
        h.standing[0]=h.standing[1]=0;
        h.changed=true;
        h.device=device;
        h.faces.load(h.director->performances(),h.log);
        stageOn=true;
    }
    h.thread=GetCurrentThreadId();
    poll(context);
    ++h.frame;
    h.director->tick(seconds,focused);
    h.changed=true;
    if (!h.faces.frame(*h.director) || h.blocks.size()>2048) h.blocks.clear();
}

void StageMapped(ID3D11Resource *resource,UINT subresource,D3D11_MAP type,D3D11_MAPPED_SUBRESOURCE *mapped) {
    // Drivers report the size of a buffer as its pitch, which spares a look at every other resource. One that reports
    // nothing is looked at.
    if (type!=D3D11_MAP_WRITE_DISCARD || subresource || !mapped->pData) return;
    auto &h=host();
    if (const UINT pitch=mapped->RowPitch;pitch && !holds_bones(pitch) && !holds_face(pitch)) return;
    const UINT bytes=constants(resource);
    if (!holds_bones(bytes) && !holds_face(bytes)) return;
    if (holds_bones(bytes) && !h.form.ByteWidth) static_cast<ID3D11Buffer *>(resource)->GetDesc(&h.form);
    if (h.spare.empty()) h.spare.push_back(std::make_unique<float[]>(mostBytes/sizeof(float)));
    // The game writes into ordinary memory, and that is copied to the buffer: reading the buffer back would be slow.
    Mapped m{resource,mapped->pData,h.spare.back().release(),bytes};
    h.spare.pop_back();
    h.open.push_back(m);
    mapped->pData=m.ours;
}
void StageUnmapping(ID3D11Resource *resource,UINT subresource) {
    auto &h=host();
    if (h.open.empty() || subresource) return;
    for (size_t i=h.open.size();i--;) if (h.open[i].resource==resource) {
        const auto m=h.open[i];
        std::memcpy(m.game,m.ours,m.bytes);
        if (holds_bones(m.bytes)) store(resource,m.ours);
        else std::memcpy(&h.blocks[resource],m.ours,sizeof(stage::FaceBlock));
        h.spare.emplace_back(m.ours);
        h.open.erase(h.open.begin()+ptrdiff_t(i));
        return;
    }
}
void StageUpdated(ID3D11Resource *resource,const D3D11_BOX *box,const void *data) {
    if (box || !data || !resource) return;
    auto &h=host();
    const UINT bytes=constants(resource);
    if (holds_face(bytes)) std::memcpy(&h.blocks[resource],data,sizeof(stage::FaceBlock));
    if (!holds_bones(bytes)) return;
    if (!h.form.ByteWidth) h.form={bytes,D3D11_USAGE_DYNAMIC,D3D11_BIND_CONSTANT_BUFFER,D3D11_CPU_ACCESS_WRITE,0,0};
    store(resource,data);
}
void StageCreated(ID3D11Buffer *buffer,const D3D11_BUFFER_DESC &desc,const D3D11_SUBRESOURCE_DATA *data) {
    if (!data || !data->pSysMem || !(desc.BindFlags&D3D11_BIND_CONSTANT_BUFFER) || desc.ByteWidth<leastBytes || desc.ByteWidth>mostBytes) return;
    auto &h=host();
    // Buffers may be made on any thread, tables only count on the one that draws.
    if (GetCurrentThreadId()!=h.thread) return;
    if (!h.form.ByteWidth) h.form={desc.ByteWidth,D3D11_USAGE_DYNAMIC,D3D11_BIND_CONSTANT_BUFFER,D3D11_CPU_ACCESS_WRITE,0,0};
    store(buffer,data->pSysMem);
}
void StageConstants(UINT start,UINT count,ID3D11Buffer *const *buffers,const UINT *first) {
    if (start>firstSlot+1 || start+count<=objectSlot) return;
    auto &h=host();
    for (UINT i=0;i<count;++i) {
        const UINT slot=start+i;
        const void *b=buffers?buffers[i]:nullptr;
        if (slot==objectSlot) h.object=b;
        else if (slot==firstSlot || slot==firstSlot+1) {
            // A window into a buffer is not a table of its own.
            h.slots[slot-firstSlot]=first && first[i]?nullptr:b;
            if (h.standing[slot-firstSlot]) h.displaced[slot-firstSlot].Reset();
            h.standing[slot-firstSlot]=0;
            h.changed=true;
        }
    }
}

ID3D11Buffer *StageBehind(UINT slot,ID3D11Buffer *bound) {
    const auto &h=host();
    const UINT i=slot-firstSlot;
    return i<2 && h.standing[i] && h.displaced[i]?h.displaced[i].Get():bound;
}

void StageDraw(ID3D11DeviceContext1 *context,UINT count,UINT first,INT base,const D3D11_INPUT_ELEMENT_DESC *elements,UINT elementCount,uint64_t id) {
    auto &h=host();
    if (h.changed) {
        h.changed=false;
        const auto &cast=h.director->cast();
        h.carries=cast.holds(h.slots[1]) || cast.holds(h.slots[0]);
    }
    if (!h.carries || !count || !elements) return;
    stage::Draw d;
    d.range={first,count,base};
    d.slots[0]=h.slots[0];
    d.slots[1]=h.slots[1];
    d.object=h.object;
    if (!h.director->cast().recall(d)) {
        const auto &l=layout(id,elements,elementCount);
        if (!l.usable) return;
        ComPtr<ID3D11Buffer> vertices,indices;
        UINT stride,offset;
        DXGI_FORMAT format;
        context->IAGetVertexBuffers(l.positionSlot,1,&vertices,&stride,&offset);
        context->IAGetIndexBuffer(&indices,&format,&offset);
        if (!vertices || !indices) return;
        // Only compared from here on, never used.
        d.vertices=vertices.Get();
        d.indices=indices.Get();
        d.range.first+=offset/(format==DXGI_FORMAT_R32_UINT?4:2);
    }
    stage::Answer a;
    const bool swapped=h.director->cast().draw(d,a);
    if (h.faces.watching() && swapped && a.actor && (h.frame&15)==0) {
        // The results of the shape keys are read as vertices.
        ID3D11Buffer *bound[8]{};
        UINT strides[8],offsets[8];
        context->IAGetVertexBuffers(0,8,bound,strides,offsets);
        for (auto *b:bound) if (b) {
            h.faces.drawn(*h.director,a.actor,b);
            look_at_wearer(context,a.actor,b,layout(id,elements,elementCount));
            b->Release();
        }
    }
    if (!swapped) {
        if (h.standing[0] || h.standing[1]) restore(context);
        return;
    }
    if (a.fetch && !fetch(context,a.fetch,layout(id,elements,elementCount)))
        h.director->cast().geometry(a.fetch,[]() -> mira::rig::Mesh {throw std::runtime_error("its vertices cannot be read back");});
    if (a.locate) locate(context,a.locate);
    for (UINT i=0;i<2;++i) {
        if (a.slots[i].id==h.standing[i]) continue;
        if (!a.slots[i].id) {
            context->VSSetConstantBuffers(firstSlot+i,1,h.displaced[i].GetAddressOf());
            h.displaced[i].Reset();
            h.standing[i]=0;
        } else if (auto *b=upload(context,a.slots[i])) {
            if (!h.standing[i]) context->VSGetConstantBuffers(firstSlot+i,1,h.displaced[i].ReleaseAndGetAddressOf());
            context->VSSetConstantBuffers(firstSlot+i,1,&b);
            h.standing[i]=a.slots[i].id;
        }
    }
}

void StageDispatch(ID3D11DeviceContext1 *context,uint64_t shader) {
    auto &h=host();
    if (shader!=stage::shapeKeyShader || !h.faces.watching()) return;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11UnorderedAccessView> view;
    ComPtr<ID3D11Resource> result;
    context->CSGetConstantBuffers(0,1,&constants);
    context->CSGetUnorderedAccessViews(0,1,&view);
    const auto it=h.blocks.find(constants.Get());
    if (!view || it==h.blocks.end()) return;
    view->GetResource(&result);
    auto block=it->second;
    const bool changed=h.faces.dispatch(*h.director,block,result.Get());
    if (const auto face=h.faces.wanted()) look_at_face(context,face,block,result.Get());
    if (!changed) return;
    D3D11_BUFFER_DESC form,have;
    constants->GetDesc(&form);
    size_t at=h.expressions.size();
    for (size_t i=0;i<h.expressions.size();++i) if (h.expressions[i].frame+keepUploads<h.frame) {
        h.expressions[i].buffer->GetDesc(&have);
        if (have.ByteWidth==form.ByteWidth) {at=i;break;}
    }
    if (at==h.expressions.size()) {
        form.Usage=D3D11_USAGE_DYNAMIC;
        form.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        ComPtr<ID3D11Buffer> b;
        if (at>=256 || FAILED(h.device->CreateBuffer(&form,nullptr,&b))) return;
        h.expressions.push_back({0,0,std::move(b)});
    }
    auto &u=h.expressions[at];
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(context->Map(u.buffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&m))) return;
    std::memcpy(m.pData,&block,sizeof block);
    context->Unmap(u.buffer.Get(),0);
    u.frame=h.frame;
    context->CSSetConstantBuffers(0,1,u.buffer.GetAddressOf());
    h.own=std::move(constants);
}
void StageDispatched(ID3D11DeviceContext1 *context) {
    auto &h=host();
    if (!h.own) return;
    context->CSSetConstantBuffers(0,1,h.own.GetAddressOf());
    h.own.Reset();
}

stage::Reply StageCommand(std::span<const std::string> words) {
    auto &h=host();
    if (!h.director) return {{},"not_ready"};
    return stage::Faces::mine(words)?h.faces.command(words):h.director->command(words);
}
}
