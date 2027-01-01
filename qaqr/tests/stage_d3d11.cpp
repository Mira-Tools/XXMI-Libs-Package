// The Direct3D 11 layer on WARP: a small game skins characters in a vertex shader, and what the shader puts out is
// compared with the dance worked out on the CPU. Draws nothing on screen.
// with: Mira/StageD3D11.cpp Mira/rig/observe.cpp Mira/rig/solve.cpp Mira/rig/store.cpp Mira/rig/dancer.cpp Mira/rig/swing.cpp Mira/motion/skeleton.cpp Mira/motion/retarget.cpp Mira/motion/vmd.cpp Mira/motion/library.cpp Mira/motion/performance.cpp Mira/motion/formation.cpp Mira/motion/pmx.cpp Mira/motion/contact.cpp Mira/motion/puppet.cpp Mira/MediaFoundation.cpp Mira/AudioMixer.cpp Mira/AudioDecode.cpp Mira/AudioOutput.cpp Mira/GameVolume.cpp Mira/Audio.cpp Mira/stage/settings.cpp Mira/stage/cast.cpp Mira/stage/director.cpp Mira/stage/soundtrack.cpp Mira/stage/faces.cpp Mira/stage/expressions.cpp
#include "synthetic_character.h"
#include "synthetic_motion.h"
#include "synthetic_face.h"
#include "../../DirectX11/Mira/StageD3D11.h"
#include "../../DirectX11/Mira/stage/company.h"
#include "../../DirectX11/Mira/stage/faces.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <chrono>
#include <iostream>
#pragma comment(lib,"d3d11.lib")
#pragma comment(lib,"d3dcompiler.lib")
#pragma comment(lib,"dxguid.lib")
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"user32.lib")

using namespace synthetic;
using namespace mira;
using Microsoft::WRL::ComPtr;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";failed=true;}} while(0)
#define MUST(x) do {if (FAILED(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";exit(1);}} while(0)
static bool failed;

constexpr const char *shader=R"(
cbuffer Object : register(b2) {row_major float4x4 world;};
cbuffer Previous : register(b3) {float4 before[768];};
cbuffer Bones : register(b4) {float4 bones[768];};
struct In {float3 p : ATTRIBUTE0;uint4 b0 : ATTRIBUTE3;float4 w0 : ATTRIBUTE4;uint4 b1 : ATTRIBUTE14;float4 w1 : ATTRIBUTE15;};
struct Out {float3 now : NOW;float3 old : OLD;float4 at : SV_Position;};
float3 skin(uint b,float3 p) {return float3(dot(bones[b*3],float4(p,1)),dot(bones[b*3+1],float4(p,1)),dot(bones[b*3+2],float4(p,1)));}
float3 skinOld(uint b,float3 p) {return float3(dot(before[b*3],float4(p,1)),dot(before[b*3+1],float4(p,1)),dot(before[b*3+2],float4(p,1)));}
Out main(In i) {
    Out o;o.now=0;o.old=0;
    for (int k=0;k<4;++k) {
        o.now+=skin(i.b0[k],i.p)*i.w0[k]+skin(i.b1[k],i.p)*i.w1[k];
        o.old+=skinOld(i.b0[k],i.p)*i.w0[k]+skinOld(i.b1[k],i.p)*i.w1[k];
    }
    o.at=mul(float4(o.now,1),world);
    return o;
})";

struct Body {
    const Character *who;
    float phase;
    ComPtr<ID3D11Buffer> positions,skin,indices;
    std::vector<ComPtr<ID3D11Buffer>> tables,before;
    ComPtr<ID3D11Buffer> object,keys;    // keys: what the shader for shape keys put out, read as vertices
    Made face;
    std::vector<stage::Guess> guesses;
    std::vector<std::vector<Affine>> game,old;
    std::vector<std::vector<Vec3>> now,previous; // per section, per index, from the graphics card
    bool hidden{};
    float aside{};
};

int main() {
    const auto folder=std::filesystem::absolute("stage-d3d11-case");
    std::filesystem::remove_all(folder); // made by this test only
    auto dance=dance_motion(4);
    // A face that says one long "a".
    stage::FaceBlock face{};
    for (uint32_t i=0;i<128;++i) face.places[i]=std::min(i,30u)*64;
    face.weights[2]=.3f;face.weights[5]=.6f;
    dance.morphs["あ"].keys={{0,.75f}};
    {
        char key[32];
        snprintf(key,sizeof key,"%016llx",static_cast<unsigned long long>(stage::face_key(face)));
        std::filesystem::create_directories(folder/"MMD");
        std::ofstream(folder/"MMD"/"faces.ini")<<"[face "<<key<<"]\nあ = 2\n";
    }
    save_vmd(folder/"MMD"/"One"/"motion.vmd",dance);
    save_vmd(folder/"MMD"/"Two"/"motion.vmd",dance);
    save_vmd(folder/"MMD"/"Two"/"motion2.vmd",dance_motion(7));
    std::ofstream(folder/"mira-stage.ini")<<"[stage]\nfade=0\ncloth=live\n";

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> base;
    ComPtr<ID3D11DeviceContext1> context;
    const D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
    HRESULT made=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,&level,1,D3D11_SDK_VERSION,&device,nullptr,&base);
    const bool checked=SUCCEEDED(made);
    if (!checked) MUST(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,&level,1,D3D11_SDK_VERSION,&device,nullptr,&base));
    MUST(base.As(&context));
    ComPtr<ID3D11InfoQueue> messages;
    if (checked) device.As(&messages);

    ComPtr<ID3DBlob> code,errors;
    if (FAILED(D3DCompile(shader,strlen(shader),nullptr,nullptr,nullptr,"main","vs_5_0",0,0,&code,&errors))) {std::cerr<<static_cast<const char *>(errors->GetBufferPointer());return 1;}
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11GeometryShader> gs;
    ComPtr<ID3D11InputLayout> layout;
    MUST(device->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&vs));
    const D3D11_SO_DECLARATION_ENTRY so[]={{0,"NOW",0,0,3,0},{0,"OLD",0,0,3,0}};
    const UINT soStride=24;
    MUST(device->CreateGeometryShaderWithStreamOutput(code->GetBufferPointer(),code->GetBufferSize(),so,2,&soStride,1,D3D11_SO_NO_RASTERIZED_STREAM,nullptr,&gs));
    const D3D11_INPUT_ELEMENT_DESC elements[]={{"ATTRIBUTE",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"ATTRIBUTE",3,DXGI_FORMAT_R8G8B8A8_UINT,4,0,D3D11_INPUT_PER_VERTEX_DATA,0},{"ATTRIBUTE",14,DXGI_FORMAT_R8G8B8A8_UINT,4,4,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"ATTRIBUTE",4,DXGI_FORMAT_R8G8B8A8_UNORM,4,8,D3D11_INPUT_PER_VERTEX_DATA,0},{"ATTRIBUTE",15,DXGI_FORMAT_R8G8B8A8_UNORM,4,12,D3D11_INPUT_PER_VERTEX_DATA,0}};
    MUST(device->CreateInputLayout(elements,5,code->GetBufferPointer(),code->GetBufferSize(),&layout));

    const auto buffer=[&](const void *data,size_t bytes,UINT bind) {
        const D3D11_BUFFER_DESC d{UINT(bytes),D3D11_USAGE_IMMUTABLE,bind,0,0,0};
        const D3D11_SUBRESOURCE_DATA s{data,0,0};
        ComPtr<ID3D11Buffer> b;
        MUST(device->CreateBuffer(&d,&s,&b));
        return b;
    };
    const auto list=styles();
    static const Character first(list[0]),second(list[2]);
    std::vector<std::unique_ptr<Body>> bodies;
    for (const auto &[c,phase]:{std::pair{&first,0.f},std::pair{&second,3.f}}) {
        auto b=std::make_unique<Body>();
        b->who=c;b->phase=phase;
        const auto &m=c->mesh;
        // A face that the shape keys move lies behind the other vertices.
        const Frame here{c->joints[size_t(c->find("Head"))].at,c->right,c->front};
        b->face=clear_face(&here);
        b->guesses=stage::guess_expressions(b->face.shape);
        auto positions=m.positions;
        positions.insert(positions.end(),b->face.shape.positions.begin(),b->face.shape.positions.end());
        for (auto &v:b->face.shape.vertices) v+=uint32_t(m.positions.size());
        b->positions=buffer(positions.data(),positions.size()*12,D3D11_BIND_VERTEX_BUFFER);
        std::vector<uint8_t> skin;
        for (size_t v=0;v<m.positions.size();++v) {for (const auto x:m.bones[v]) skin.push_back(uint8_t(x));for (const auto x:m.weights[v]) skin.push_back(x);}
        b->skin=buffer(skin.data(),skin.size(),D3D11_BIND_VERTEX_BUFFER);
        std::vector<uint16_t> narrow(m.indices.begin(),m.indices.end());
        b->indices=buffer(narrow.data(),narrow.size()*2,D3D11_BIND_INDEX_BUFFER);
        bodies.push_back(std::move(b));
    }
    UINT largest{};
    for (const auto &b:bodies) for (const auto &r:b->who->ranges) largest=std::max(largest,r.count);
    ComPtr<ID3D11Buffer> streamed,back;
    {
        const D3D11_BUFFER_DESC d{largest*soStride,D3D11_USAGE_DEFAULT,D3D11_BIND_STREAM_OUTPUT,0,0,0},r{largest*soStride,D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0,0};
        MUST(device->CreateBuffer(&d,nullptr,&streamed));
        MUST(device->CreateBuffer(&r,nullptr,&back));
    }
    // The game's pools of constants.
    std::vector<std::pair<ComPtr<ID3D11Buffer>,int>> pools[2];
    int frame=0;
    const auto take=[&](int kind) {
        auto &pool=pools[kind];
        for (size_t i=0;i<pool.size();++i) if (pool[i].second+3<frame) {auto b=pool[i].first;pool.erase(pool.begin()+ptrdiff_t(i));return b;}
        const D3D11_BUFFER_DESC d{kind?1024u:16384u,D3D11_USAGE_DYNAMIC,D3D11_BIND_CONSTANT_BUFFER,D3D11_CPU_ACCESS_WRITE,0,0};
        ComPtr<ID3D11Buffer> b;
        MUST(device->CreateBuffer(&d,nullptr,&b));
        return b;
    };
    double spent{},drawSpent{};
    int passes=1;
    const auto clockNow=[] {return std::chrono::steady_clock::now();};
    // The calls HackerContext makes around the game's own.
    const auto fill=[&](ID3D11Buffer *b,const void *data,size_t bytes) {
        D3D11_MAPPED_SUBRESOURCE m;
        MUST(context->Map(b,0,D3D11_MAP_WRITE_DISCARD,0,&m));
        auto t=clockNow();
        if (Mira::StageOn()) Mira::StageMapped(b,0,D3D11_MAP_WRITE_DISCARD,&m);
        spent+=std::chrono::duration<double,std::milli>(clockNow()-t).count();
        std::memcpy(m.pData,data,bytes);
        t=clockNow();
        if (Mira::StageOn()) Mira::StageUnmapping(b,0);
        spent+=std::chrono::duration<double,std::milli>(clockNow()-t).count();
        context->Unmap(b,0);
    };
    const auto constants=[&](UINT slot,ID3D11Buffer *b) {
        context->VSSetConstantBuffers(slot,1,&b);
        if (Mira::StageOn()) Mira::StageConstants(slot,1,&b);
    };
    const auto play=[&](bool read) {
        ++frame;
        for (auto &b:bodies) if (!b->hidden) {
            b->old=b->game;
            b->game=b->who->fill(b->who->pose(b->who->idle(float(frame)/60+b->phase)));
            for (auto &t:b->before) pools[0].push_back({t,frame});
            b->before=b->tables;
            b->tables.clear();
            if (b->object) pools[1].push_back({b->object,frame});
            b->object=take(1);
            float world[256]{};
            world[0]=world[5]=world[10]=world[15]=1;
            world[12]=500+b->phase*100+b->aside;world[13]=-300;world[14]=20;
            fill(b->object.Get(),world,sizeof world);
            for (const auto &t:b->game) {b->tables.push_back(take(0));fill(b->tables.back().Get(),t[0].m,12288);}
        }
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
        context->IASetInputLayout(layout.Get());
        context->VSSetShader(vs.Get(),nullptr,0);
        context->GSSetShader(gs.Get(),nullptr,0);
        const D3D11_VIEWPORT port{0,0,16,16,0,1};
        context->RSSetViewports(1,&port);
        for (int pass=0;pass<passes;++pass) for (auto &b:bodies) if (!b->hidden) {
            const UINT stride=12,skinStride=16,zero=0;
            context->IASetVertexBuffers(0,1,b->positions.GetAddressOf(),&stride,&zero);
            context->IASetVertexBuffers(4,1,b->skin.GetAddressOf(),&skinStride,&zero);
            context->IASetVertexBuffers(6,1,b->keys.GetAddressOf(),&skinStride,&zero);
            context->IASetIndexBuffer(b->indices.Get(),DXGI_FORMAT_R16_UINT,0);
            constants(2,b->object.Get());
            b->now.resize(b->who->ranges.size());
            b->previous.resize(b->who->ranges.size());
            for (size_t s=0;s<b->who->ranges.size();++s) {
                const auto &r=b->who->ranges[s];
                constants(3,s<b->before.size()?b->before[s].Get():b->tables[s].Get());
                constants(4,b->tables[s].Get());
                const UINT start=0;
                if (read) context->SOSetTargets(1,streamed.GetAddressOf(),&start);
                const auto t=clockNow();
                if (Mira::StageOn()) Mira::StageDraw(context.Get(),r.count,r.first,r.base,elements,5,1);
                drawSpent+=std::chrono::duration<double,std::milli>(clockNow()-t).count();
                if (!read) continue;
                context->DrawIndexed(r.count,r.first,r.base);
                ID3D11Buffer *none=nullptr;
                context->SOSetTargets(1,&none,&start);
                context->CopyResource(back.Get(),streamed.Get());
                D3D11_MAPPED_SUBRESOURCE m;
                MUST(context->Map(back.Get(),0,D3D11_MAP_READ,0,&m));
                b->now[s].resize(r.count);b->previous[s].resize(r.count);
                for (UINT i=0;i<r.count;++i) {
                    std::memcpy(&b->now[s][i],static_cast<const char *>(m.pData)+i*24,12);
                    std::memcpy(&b->previous[s][i],static_cast<const char *>(m.pData)+i*24+12,12);
                }
                context->Unmap(back.Get(),0);
            }
        }
        const auto t=clockNow();
        Mira::StageFrame(device.Get(),context.Get(),1/60.f,false);
        spent+=std::chrono::duration<double,std::milli>(clockNow()-t).count();
    };
    // The largest distance between what the card put out and the CPU's skin of some tables.
    const auto off=[&](const Body &b,size_t s,const std::vector<Vec3> &got,const Affine *table) {
        const auto &m=b.who->mesh;
        const auto &r=b.who->ranges[s];
        float worst=0;
        for (UINT i=0;i<r.count;++i) {
            const auto v=m.indices[r.first+i];
            Vec3 p{};
            for (int k=0;k<8;++k) if (m.weights[v][size_t(k)]) p=p+rig::transform(table[m.bones[v][size_t(k)]],m.positions[v])*(m.weights[v][size_t(k)]/255.f);
            worst=std::max(worst,math::distance(p,got[i]));
        }
        return worst;
    };

    static std::vector<std::string> lines;
    // Before the stage starts, and with it switched off, nothing changes.
    play(true);play(true);
    for (auto &b:bodies) for (size_t s=0;s<b->game.size();++s) CHECK(off(*b,s,b->now[s],b->game[s].data())<.01f);
    Mira::StageStart(folder,nullptr,[](const std::string &s) {lines.push_back(s);std::cout<<s<<"\n";});
    play(false);
    CHECK(Mira::StageOn());
    auto &director=*Mira::Stage();
    int waited=0;
    const auto known=[&] {size_t n{};for (const auto &p:director.crowd()) n+=p.rig!=0;return n;};
    for (;known()<2 && waited<6000;++waited) {play(false);Sleep(1);}
    CHECK(known()==2);
    std::cout<<"both rigs known after "<<waited<<" frames\n";
    // Watching alone changes nothing on the card.
    play(true);
    for (auto &b:bodies) for (size_t s=0;s<b->game.size();++s) CHECK(off(*b,s,b->now[s],b->game[s].data())<.01f && off(*b,s,b->previous[s],b->old[s].data())<.01f);

    CHECK(director.play("One"));
    for (int i=0;i<3000 && director.status().phase!=stage::Status::Playing;++i) {play(false);Sleep(1);}
    CHECK(director.status().phase==stage::Status::Playing);
    for (int i=0;i<40;++i) play(false);
    // The same dance on the CPU, on the rig the stage kept.
    size_t lead=bodies.size();
    for (size_t i=0;i<bodies.size();++i) {
        rig::Rig r;
        for (const auto &e:std::filesystem::directory_iterator(folder/"mira-rigs")) {
            const uint64_t key=std::stoull(e.path().stem().string(),nullptr,16);
            rig::Rig one;
            if (!rig::load(folder/"mira-rigs",key,one) || one.sections.size()!=bodies[i]->who->ranges.size()) continue;
            bool same=true;
            for (size_t s=0;s<one.sections.size();++s) same=same && one.sections[s].range==bodies[i]->who->ranges[s];
            if (same) r=one;
        }
        CHECK(!r.bones.empty());
        const auto source=motion::standard_skeleton();
        const motion::Solver solver(source,dance);
        rig::Dancer check(std::make_shared<const rig::Rig>(r),source);
        motion::Pose pose;
        float worst=0,worstOld=0,still=0;
        for (int f=0;f<6;++f) {
            const double time=director.status().time;
            solver.evaluate(time*30,pose);
            check.step(pose,{},1,rig::Cloth::Live,true,1/60.f);
            play(true);
            const auto &b=*bodies[i];
            auto want=b.game,old=b.old;
            for (size_t s=0;s<want.size();++s) check.see(s,b.game[s][0].m);
            for (size_t s=0;s<want.size();++s) {
                check.table(s,b.game[s][0].m,want[s][0].m);
                check.before(s,b.old[s][0].m,old[s][0].m);
                still=std::max(still,off(b,s,b.now[s],b.game[s].data()));
                worst=std::max(worst,off(b,s,b.now[s],want[s].data()));
                if (f) worstOld=std::max(worstOld,off(b,s,b.previous[s],old[s].data()));
            }
        }
        if (still<.01f) continue; // the one that does not dance
        lead=i;
        std::cout<<"skin on the card within "<<worst<<" cm of the dance, last frame's within "<<worstOld<<" cm, "<<still<<" cm away from the game's pose\n";
        CHECK(worst<.02f && worstOld<.02f && still>20);
    }
    CHECK(lead<bodies.size());
    CHECK(director.view().placed==false || director.view().origin.y==-300);

    // What it costs while one of two characters dances, in eight passes.
    passes=8;
    for (int i=0;i<30;++i) play(false);
    spent=drawSpent=0;
    for (int i=0;i<200;++i) play(false);
    std::cout<<"one dancer of two characters, eight passes: tables and frame "<<spent/200<<" ms, draws "<<drawSpent/200<<" ms a frame\n";
    passes=1;

    // The shader that adds shape keys up gets the weights of the motion, on a buffer of its own, and only then.
    {
        const D3D11_BUFFER_DESC results{65536,D3D11_USAGE_DEFAULT,D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_VERTEX_BUFFER,0,0,0};
        ComPtr<ID3D11Buffer> moved,block,copy;
        ComPtr<ID3D11UnorderedAccessView> view;
        MUST(device->CreateBuffer(&results,nullptr,&moved));
        const D3D11_UNORDERED_ACCESS_VIEW_DESC form{DXGI_FORMAT_R32_UINT,D3D11_UAV_DIMENSION_BUFFER,{.Buffer={0,16384,0}}};
        MUST(device->CreateUnorderedAccessView(moved.Get(),&form,&view));
        const D3D11_BUFFER_DESC d{2048,D3D11_USAGE_DYNAMIC,D3D11_BIND_CONSTANT_BUFFER,D3D11_CPU_ACCESS_WRITE,0,0},r{2048,D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0,0};
        MUST(device->CreateBuffer(&d,nullptr,&block));
        MUST(device->CreateBuffer(&r,nullptr,&copy));
        const auto weights=[&](uint64_t hash) {
            fill(block.Get(),&face,sizeof face);
            context->CSSetConstantBuffers(0,1,block.GetAddressOf());
            context->CSSetUnorderedAccessViews(0,1,view.GetAddressOf(),nullptr);
            Mira::StageDispatch(context.Get(),hash);
            ComPtr<ID3D11Buffer> bound;
            context->CSGetConstantBuffers(0,1,&bound);
            context->CopyResource(copy.Get(),bound.Get());
            Mira::StageDispatched(context.Get());
            ComPtr<ID3D11Buffer> after;
            context->CSGetConstantBuffers(0,1,&after);
            CHECK(after.Get()==block.Get());
            ID3D11UnorderedAccessView *none=nullptr;
            context->CSSetUnorderedAccessViews(0,1,&none,nullptr);
            D3D11_MAPPED_SUBRESOURCE m;
            MUST(context->Map(copy.Get(),0,D3D11_MAP_READ,0,&m));
            stage::FaceBlock out;
            std::memcpy(&out,m.pData,sizeof out);
            context->Unmap(copy.Get(),0);
            CHECK(!std::memcmp(out.places,face.places,sizeof out.places) && out.weights[5]==.6f);
            return out.weights[2];
        };
        constexpr uint64_t loader=0x9bf4420c82102011;
        CHECK(std::abs(weights(loader)-.75f)<1e-5f && weights(loader+1)==.3f);
        using Words=std::vector<std::string>;
        const auto ask=[](const Words &words) {const auto r=Mira::StageCommand(words);return r.error?std::string("error ")+r.error:r.fields;};
        CHECK(ask({"faces"}).find("\"keys\":30,\"weights\":{\"2\":0.300,\"5\":0.600}")!=std::string::npos);
        char key[32];
        snprintf(key,sizeof key,"%016llx",static_cast<unsigned long long>(stage::face_key(face)));
        CHECK(ask({"face",key,"2","0.9"}).empty() && std::abs(weights(loader)-.9f)<1e-5f);
        CHECK(ask({"face","off"}).empty() && std::abs(weights(loader)-.75f)<1e-5f && ask({"face","1","2"})=="error malformed" && ask({"face","1","200","1"})=="error range");
        CHECK(ask({"status"}).find("\"phase\":\"playing\"")!=std::string::npos);
        // A face that stands still keeps its weights: what follows would fail the look at the fifth in there.
        director.hold(true);
        for (int i=0;i<3;++i) play(false);
        const float smile=weights(loader);
        face.weights[2]=.1f;face.weights[5]=.05f;
        play(false);
        CHECK(weights(loader)==smile);
        face.weights[2]=.3f;face.weights[5]=.6f;
        director.hold(false);
        for (int i=0;i<3;++i) play(false);
        CHECK(!director.posing());

        // A face that no file describes: its keys are read back from the shader's buffers and guessed.
        const auto &made=bodies[lead]->face;
        const auto &guesses=bodies[lead]->guesses;
        const auto open=std::find_if(guesses.begin(),guesses.end(),[](const auto &g) {return g.expression=="あ";});
        CHECK(open!=guesses.end() && open->confidence>stage::sureEnough);
        constexpr uint32_t before=100; // entries of another batch
        std::vector<uint32_t> ids(before);
        std::vector<uint16_t> moves(before*6);
        const auto half=[](float v) {
            const auto bits=std::bit_cast<uint32_t>(v);
            const int exponent=int(bits>>23&255)-112;
            return uint16_t((bits>>16&0x8000)|(exponent<=0?0:uint32_t(exponent)<<10|(bits>>13&1023)));
        };
        for (size_t i=0;i<made.shape.vertices.size();++i) {
            ids.push_back(made.shape.vertices[i]);
            const auto &d=made.shape.moves[i];
            for (const float v:{d.x,d.y,d.z,0.f,0.f,0.f}) moves.push_back(half(v));
        }
        const auto idBuffer=buffer(ids.data(),ids.size()*4,D3D11_BIND_SHADER_RESOURCE),moveBuffer=buffer(moves.data(),moves.size()*2,D3D11_BIND_SHADER_RESOURCE);
        ComPtr<ID3D11ShaderResourceView> views[2];
        const D3D11_SHADER_RESOURCE_VIEW_DESC idForm{DXGI_FORMAT_R32_UINT,D3D11_SRV_DIMENSION_BUFFER,{.Buffer={{0},{UINT(ids.size())}}}},
            moveForm{DXGI_FORMAT_R16_FLOAT,D3D11_SRV_DIMENSION_BUFFER,{.Buffer={{0},{UINT(moves.size())}}}};
        MUST(device->CreateShaderResourceView(idBuffer.Get(),&idForm,&views[0]));
        MUST(device->CreateShaderResourceView(moveBuffer.Get(),&moveForm,&views[1]));
        context->CSSetShaderResources(0,2,views[0].GetAddressOf());
        face={};
        std::copy(made.shape.places.begin(),made.shape.places.end(),face.places);
        const float first=float(before);
        std::memcpy(&face.rest[5],&first,4);
        face.weights[2]=.3f;face.weights[5]=.6f;
        bodies[lead]->keys=moved;
        float shown=0;
        const auto value=[&] {
            fill(block.Get(),&face,sizeof face);
            context->CSSetConstantBuffers(0,1,block.GetAddressOf());
            context->CSSetUnorderedAccessViews(0,1,view.GetAddressOf(),nullptr);
            Mira::StageDispatch(context.Get(),loader);
            ComPtr<ID3D11Buffer> bound;
            context->CSGetConstantBuffers(0,1,&bound);
            context->CopyResource(copy.Get(),bound.Get());
            Mira::StageDispatched(context.Get());
            ID3D11UnorderedAccessView *none=nullptr;
            context->CSSetUnorderedAccessViews(0,1,&none,nullptr);
            D3D11_MAPPED_SUBRESOURCE m;
            MUST(context->Map(copy.Get(),0,D3D11_MAP_READ,0,&m));
            shown=static_cast<const stage::FaceBlock *>(m.pData)->weights[open->keys[0].key];
            context->Unmap(copy.Get(),0);
            return shown;
        };
        int waited=0;
        for (;waited<400 && std::abs(value()-.75f)>1e-3f;++waited) {play(false);Sleep(2);}
        std::cout<<"a face is understood "<<waited<<" frames after it was first seen, its \"a\" stands at "<<shown<<"\n";
        CHECK(waited && std::abs(shown-.75f)<1e-3f && ask({"faces"}).find("\"by\":\"guess\"")!=std::string::npos);
        bodies[lead]->keys.Reset();
        ID3D11ShaderResourceView *none[2]{};
        context->CSSetShaderResources(0,2,none);
    }

    // After the end the game's own buffers are back, though the game does not bind them again.
    director.stop();
    for (int i=0;i<5;++i) play(false);
    play(true);
    for (auto &b:bodies) for (size_t s=0;s<b->game.size();++s) CHECK(off(*b,s,b->now[s],b->game[s].data())<.01f && off(*b,s,b->previous[s],b->old[s].data())<.01f);
    const std::vector<std::string> switchOff{"off"};
    CHECK(!Mira::StageCommand(switchOff).error);
    play(false);
    CHECK(!Mira::StageOn());

    // Everybody stands still, though the stage is off and another character is here whose skeleton nobody knows.
    static const Character third(list[1]);
    {
        auto b=std::make_unique<Body>();
        b->who=&third;b->phase=5;
        const auto &m=third.mesh;
        b->positions=buffer(m.positions.data(),m.positions.size()*12,D3D11_BIND_VERTEX_BUFFER);
        std::vector<uint8_t> skin;
        for (size_t v=0;v<m.positions.size();++v) {for (const auto x:m.bones[v]) skin.push_back(uint8_t(x));for (const auto x:m.weights[v]) skin.push_back(x);}
        b->skin=buffer(skin.data(),skin.size(),D3D11_BIND_VERTEX_BUFFER);
        std::vector<uint16_t> narrow(m.indices.begin(),m.indices.end());
        b->indices=buffer(narrow.data(),narrow.size()*2,D3D11_BIND_INDEX_BUFFER);
        for (const auto &r:third.ranges) largest=std::max(largest,r.count);
        const D3D11_BUFFER_DESC d{largest*soStride,D3D11_USAGE_DEFAULT,D3D11_BIND_STREAM_OUTPUT,0,0,0},r{largest*soStride,D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0,0};
        MUST(device->CreateBuffer(&d,nullptr,streamed.ReleaseAndGetAddressOf()));
        MUST(device->CreateBuffer(&r,nullptr,back.ReleaseAndGetAddressOf()));
        bodies.push_back(std::move(b));
    }
    for (int i=0;i<5;++i) play(false);
    director.hold(true);
    for (int i=0;i<4;++i) play(false);
    play(true);
    std::vector<std::vector<std::vector<Vec3>>> posed;
    for (auto &b:bodies) posed.push_back(b->now);
    const auto moved=[&](bool before) {
        float most=0;
        for (size_t i=0;i<bodies.size();++i) for (size_t s=0;s<posed[i].size();++s) for (size_t v=0;v<posed[i][s].size();++v)
            most=std::max(most,math::distance(posed[i][s][v],(before?bodies[i]->previous:bodies[i]->now)[s][v]));
        return most;
    };
    float gone=0;
    spent=drawSpent=0;
    passes=8;
    for (int i=0;i<100;++i) play(false);
    std::cout<<"three characters stand still, eight passes: tables and frame "<<spent/100<<" ms, draws "<<drawSpent/100<<" ms a frame\n";
    passes=1;
    for (int i=0;i<30;++i) {
        play(true);
        CHECK(moved(false)==0 && moved(true)==0);
        for (auto &b:bodies) gone=std::max(gone,off(*b,0,b->now[0],b->game[0].data()));
    }
    std::cout<<"nobody moved, the game went on by "<<gone<<" cm\n";
    CHECK(gone>1);
    director.hold(false);
    play(false);
    // The first frame after it: the game's pose, and where everybody was before.
    play(true);
    CHECK(moved(false)>1 && moved(true)==0);
    for (auto &b:bodies) for (size_t s=0;s<b->game.size();++s) CHECK(off(*b,s,b->now[s],b->game[s].data())<.01f);
    play(false);
    play(true);
    for (auto &b:bodies) for (size_t s=0;s<b->game.size();++s) CHECK(off(*b,s,b->now[s],b->game[s].data())<.01f && off(*b,s,b->previous[s],b->old[s].data())<.01f);
    for (int i=0;i<3;++i) play(false);
    CHECK(!Mira::StageOn() && !director.on());

    // A double: the same buffers, the same bones in every frame, another place. It is drawn first.
    {
        for (auto &b:bodies) b->hidden=true;
        auto &player=*bodies[0];
        auto twin=std::make_unique<Body>();
        twin->who=player.who;twin->phase=player.phase;twin->aside=120;
        twin->positions=player.positions;twin->skin=player.skin;twin->indices=player.indices;
        bodies.insert(bodies.begin(),std::move(twin));
        auto &one=*bodies[1],&two=*bodies[0];
        one.hidden=false;
        stage::company().gather(500+one.phase*100,-300,20);
        CHECK(!Mira::StageCommand(std::vector<std::string>{"on"}).error);
        director.option("blend","0");
        for (int i=0;i<1500 && known()<2;++i) {play(false);Sleep(1);}
        const auto begin=[&](const char *set,uint32_t dancers) {
            CHECK(director.play(set));
            for (int i=0;i<3000 && (director.status().phase!=stage::Status::Playing || director.status().current<0);++i) {play(false);Sleep(1);}
            for (int i=0;i<30;++i) play(false);
            CHECK(director.status().dancers==dancers);
        };
        // How far apart two bodies are shown, and a body from the game's pose: the least and the most of their sections.
        const auto between=[&] {
            float least=1e9f,most=0;
            for (size_t s=0;s<one.now.size();++s) {
                float away=0;
                for (size_t v=0;v<one.now[s].size();++v) away=std::max(away,math::distance(one.now[s][v],two.now[s][v]));
                least=std::min(least,away);most=std::max(most,away);
            }
            return std::pair{least,most};
        };
        const auto dances=[&](const Body &b) {
            float least=1e9f;
            for (size_t s=0;s<b.game.size();++s) least=std::min(least,off(b,s,b.now[s],b.game[s].data()));
            return least>1;
        };
        begin("One",1);
        for (int i=0;i<8;++i) {
            play(true);
            CHECK(dances(one) && !dances(two)); // the player's
        }
        director.stop();
        for (int i=0;i<30;++i) play(false);
        begin("Two",2);
        float least=1e9f;
        for (int i=0;i<12;++i) {
            play(true);
            CHECK(dances(one) && dances(two));
            least=std::min(least,between().first);
        }
        std::cout<<"two doubles dance a part each, no section of them closer than "<<least<<" cm\n";
        CHECK(least>1);
        director.stop();
        for (int i=0;i<30;++i) play(false);
        director.option("squad","on");
        begin("One",2);
        float most=0;
        for (int i=0;i<12;++i) {
            play(true);
            CHECK(dances(one) && dances(two));
            most=std::max(most,between().second);
        }
        std::cout<<"and one part together, within "<<most<<" cm\n";
        CHECK(most<.05f);
        director.stop();
        for (int i=0;i<30;++i) play(false);
        stage::company().leave();
        CHECK(!Mira::StageCommand(switchOff).error);
        for (int i=0;i<3;++i) play(false);
        CHECK(!Mira::StageOn());
    }
    if (messages) {
        const auto count=messages->GetNumStoredMessages();
        int serious=0;
        for (UINT64 i=0;i<count;++i) {
            SIZE_T size{};
            messages->GetMessage(i,nullptr,&size);
            std::vector<char> data(size);
            auto *m=reinterpret_cast<D3D11_MESSAGE *>(data.data());
            messages->GetMessage(i,m,&size);
            if (m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING && serious++<5) std::cout<<m->pDescription<<"\n";
        }
        CHECK(serious==0);
    } else std::cout<<"(without the debug layer)\n";
    if (failed) return 1;
    std::cout<<"Direct3D 11 stage checks passed\n";
}
