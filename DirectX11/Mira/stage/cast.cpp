#include "cast.h"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace mira::stage {
namespace {
constexpr uint32_t windowFrames=24;     // to learn which sections a mesh is made of
constexpr uint32_t staleFrames=90;      // until a character that is not drawn is forgotten
constexpr uint32_t patience=1800;       // frames until a mesh that was refused is looked at again
constexpr uint32_t leastDetail=3000;    // indices of something worth looking at
constexpr uint32_t firstSolve=12,solveStep=12;
uint64_t hash_ranges(std::vector<rig::Range> ranges) {
    std::sort(ranges.begin(),ranges.end(),[](const auto &a,const auto &b) {return a.first<b.first;});
    uint64_t h=0x51ed270b9f3cab7d;
    for (const auto &r:ranges) for (const uint64_t v:{uint64_t(r.first),uint64_t(r.count),uint64_t(uint32_t(r.base))}) h=(h^v)*0x9e3779b97f4a7c15,h^=h>>29;
    return h;
}
std::string hex(uint64_t v) {
    char text[20];
    snprintf(text,sizeof text,"%016llx",static_cast<unsigned long long>(v));
    return text;
}
}

rig::Mesh decode(const Source &s) {
    if (!s.positions || !s.skin || !s.indices || s.positionStride<12 || !s.skinStride || s.bones.empty() || s.bones.size()!=s.weights.size() || s.bones.size()>2)
        throw std::runtime_error("the vertices have another form than expected");
    const size_t count=std::min((s.positionBytes-std::min<size_t>(s.positionBytes,s.positionOffset))/s.positionStride,s.skinBytes/s.skinStride);
    if (!count || count>4000000) throw std::runtime_error("the mesh has no usable size");
    rig::Mesh m;
    m.positions.resize(count);
    m.bones.resize(count);
    m.weights.resize(count);
    for (size_t v=0;v<count;++v) {
        std::memcpy(&m.positions[v],s.positions+s.positionOffset+v*s.positionStride,12);
        const auto at=s.skin+v*s.skinStride;
        for (size_t g=0;g<s.bones.size();++g) for (size_t k=0;k<4;++k) {
            const auto from=at+s.bones[g];
            uint16_t bone=from[k];
            if (s.wideBones) std::memcpy(&bone,from+2*k,2);
            m.bones[v][g*4+k]=bone;
            m.weights[v][g*4+k]=at[s.weights[g]+k];
        }
    }
    const size_t indices=s.indexBytes/(s.wide?4:2);
    m.indices.resize(indices);
    if (s.wide) std::memcpy(m.indices.data(),s.indices,indices*4);
    else for (size_t i=0;i<indices;++i) {uint16_t v;std::memcpy(&v,s.indices+2*i,2);m.indices[i]=v;}
    return m;
}

// What the worker keeps about the mesh under study. Only its jobs touch it.
struct Cast::Study {
    rig::Mesh mesh;
    uint64_t key{};
    std::vector<rig::Range> ranges;
    std::unique_ptr<rig::Observer> observer;
    size_t solved{};
    bool over{};
};

void Cast::Index::insert(Table *t) {
    if ((used+1)*2>cells.size()) {
        std::vector<Table *> old(cells.size()*2);
        std::swap(old,cells);
        used=0;
        for (auto *o:old) if (o) insert(o);
    }
    const size_t mask=cells.size()-1;
    size_t i=mix(t->id)&mask;
    while (cells[i]) i=(i+1)&mask;
    cells[i]=t;
    ++used;
}

Cast::Cast(Worker &w,std::filesystem::path folder,std::function<void(const std::string &)> l):worker(w),cache(std::move(folder)),log(std::move(l)) {}
Cast::~Cast()=default;

float *Cast::write(const void *id) {
    if (!id) return nullptr;
    auto *t=find(id);
    if (!t) {
        tables.push_back(std::make_unique<Table>());
        t=tables.back().get();
        t->id=id;
        t->rows=std::make_unique<rig::Affine[]>(tableBones);
        index.insert(t);
    }
    return t->rows[0].m;
}
void Cast::written(const void *id) {
    auto *t=find(id);
    if (!t) return;
    t->revision=++revisions;
    t->frame=now;
    t->order=uint32_t(writes.size());
    writes.push_back(t);
    ++totals.tables;
}

Cast::Mesh *Cast::mesh(const void *vertices,const void *indices) {
    auto &known=meshOf[address(vertices,indices)];
    if (auto *m=mesh(known);m && m->vertices==vertices && m->indices==indices) return m;
    auto m=std::make_unique<Mesh>();
    m->id=known=nextMesh++;
    m->vertices=vertices;
    m->indices=indices;
    m->since=now;
    ++totals.meshes;
    return (meshes[m->id]=std::move(m)).get();
}
Cast::Member *Cast::member(uint32_t id) const {
    for (const auto &m:members) if (m->id==id) return m.get();
    return nullptr;
}
int Cast::section(const Model &model,const rig::Range &range) {
    for (size_t i=0;i<model.ranges.size();++i) if (model.ranges[i]==range) return int(i);
    return -1;
}

// Which character this draw belongs to. The game keeps last frame's table bound beside the current one, so a section
// leads back to the character that used that table then. That holds for any number of copies of one character.
Cast::Member &Cast::resolve(Table &t,const Table *previous,Mesh &m,const Draw &d) {
    Member *found{};
    const auto part=[&](Member &a) -> Member::Part * {
        for (auto &p:a.parts) if (p.range==d.range) return &p;
        return nullptr;
    };
    const auto free=[&](Member &a) {const auto *p=part(a);return !p || p->frame!=now || p->table==&t;};
    if (previous && previous!=&t && previous->resolved==previous->revision && previous->mesh==m.id && previous->range==d.range)
        if (auto *a=member(previous->actor);a && free(*a)) found=a;
    if (!found) {
        // The same table as before: a character whose bones stood still.
        if (t.resolved && t.mesh==m.id && t.range==d.range) if (auto *a=member(t.actor);a && a->last+2>=now && free(*a)) found=a;
    }
    if (!found && d.object) for (const auto &a:members) if (a->mesh==m.id && a->object==d.object && a->objectFrame==now && free(*a)) {found=a.get();break;}
    if (!found) {
        // The sections of one character are written one after the other.
        uint32_t least=uint32_t(m.ranges.size())+1;
        for (const auto &a:members) if (a->mesh==m.id && a->last==now && free(*a))
            for (const auto &p:a->parts) if (p.frame==now && p.table->frame==t.frame) {
                const uint32_t gap=p.order>t.order?p.order-t.order:t.order-p.order;
                if (gap<least) {least=gap;found=a.get();}
            }
    }
    if (!found) {
        // The nearest one of last frame, for tables that come without a predecessor.
        float least=60;
        for (const auto &a:members) if (a->mesh==m.id && a->last!=now) if (const auto *p=part(*a);p && p->table->rows) {
            float sum{};
            const size_t count=8;
            for (size_t b=0;b<count;++b) {
                const auto *x=p->table->rows[b].m,*y=t.rows[b].m;
                sum+=std::abs(x[3]-y[3])+std::abs(x[7]-y[7])+std::abs(x[11]-y[11]);
            }
            if (sum/count<least) {least=sum/count;found=a.get();}
        }
    }
    if (!found) {
        members.push_back(std::make_unique<Member>());
        found=members.back().get();
        found->id=nextActor++;
        found->mesh=m.id;
    }
    auto *p=part(*found);
    if (!p) {found->parts.push_back({d.range});p=&found->parts.back();}
    if (p->frame!=now) {p->lastFrame=p->frame;p->lastOrder=p->order;}
    p->table=&t;
    p->revision=t.revision;
    p->frame=now;
    p->order=t.order;
    found->last=now;
    if (d.object) {found->object=d.object;found->objectFrame=now;}
    t.resolved=t.revision;
    t.actor=found->id;
    t.mesh=m.id;
    t.range=d.range;
    return *found;
}

// All tables of a character before the first one is changed: a bone can follow another one that only a section drawn
// later shows.
void Cast::gather(Member &a,const Table &first,const Model &model) {
    a.gathered=now;
    const Member::Part *own{};
    for (const auto &p:a.parts) if (p.table==&first && p.frame==now) own=&p;
    if (own) a.dancer->see(size_t(section(model,own->range)),first.rows[0].m);
    for (size_t s=0;s<model.ranges.size();++s) {
        const Member::Part *p{};
        for (const auto &q:a.parts) if (q.range==model.ranges[s]) p=&q;
        if (!p || p==own) continue;
        const Table *t{};
        if (p->frame==now && p->table->frame==first.frame) t=p->table;
        else if (first.frame!=now && p->table->revision==p->revision) t=p->table; // nothing was written this frame
        else if (own && p->frame && p->frame==own->lastFrame) {
            // The order of the writes stays the same from frame to frame.
            const int64_t at=int64_t(own->order)+p->order-own->lastOrder;
            if (at>=0 && size_t(at)<writes.size()) t=writes[size_t(at)];
        }
        if (t && t->rows && a.dancer->agrees(s,t->rows[0].m)) a.dancer->see(s,t->rows[0].m);
    }
}

bool Cast::recall(Draw &d) const {
    const auto *t=find(d.slots[1]);
    if (!t) t=find(d.slots[0]);
    if (!t || !t->revision || t->resolved!=t->revision || !(t->range==d.range)) return false;
    const auto *m=mesh(t->mesh);
    const auto *a=member(t->actor);
    if (!m || !a || a->last!=now || m->state==Mesh::State::Asked) return false;
    d.vertices=m->vertices;
    d.indices=m->indices;
    return true;
}
bool Cast::draw(const Draw &d,Answer &answer) {
    answer={};
    auto *current=find(d.slots[1]),*previous=current?find(d.slots[0]):nullptr;
    int slot=1;
    if (!current) {
        current=find(d.slots[0]);
        slot=0;
    }
    if (!current || !current->revision || !d.range.count) return false;
    ++totals.draws;
    Mesh *m{};
    Member *a{};
    if (current->resolved==current->revision && current->range==d.range && (a=member(current->actor)) && a->last==now) m=mesh(a->mesh);
    if (!m || m->vertices!=d.vertices || m->indices!=d.indices) {
        m=mesh(d.vertices,d.indices);
        a=&resolve(*current,previous,*m,d);
        if (m->last!=now) {m->last=now;++m->window;}
        auto it=std::find_if(m->ranges.begin(),m->ranges.end(),[&](const auto &r) {return r.range==d.range;});
        if (it==m->ranges.end()) {m->ranges.push_back({d.range});it=m->ranges.end()-1;}
        if (it->last!=now) {it->last=now;++it->frames;}
    }
    if (m->state==Mesh::State::Asked) {answer.fetch=m->id;m->state=Mesh::State::Studying;}
    if (d.object && (a->dancer || a->id==watched) && a->located+16<now) {answer.locate=a->id;a->located=now;}
    if (!a->dancer) return answer.fetch || answer.locate;
    const auto &model=m->models[size_t(a->model)];
    const int s=section(model,d.range);
    if (s<0) return answer.fetch || answer.locate;
    const auto out=[&](Table &t,uint32_t pose,bool latest) -> Swap {
        auto &o=t.out[pose&1];
        if (o.pose!=pose || o.revision!=t.revision || o.section!=s) {
            if (!o.rows) o.rows=std::make_unique<rig::Affine[]>(tableBones);
            std::memcpy(o.rows.get(),t.rows.get(),tableBytes);
            if (latest) a->dancer->table(size_t(s),t.rows[0].m,o.rows[0].m);
            else a->dancer->before(size_t(s),t.rows[0].m,o.rows[0].m);
            o.pose=pose;
            o.section=s;
            o.revision=t.revision;
            o.id=++outputs;
        }
        return {o.rows[0].m,o.id};
    };
    if (a->gathered!=now) gather(*a,*current,model);
    answer.actor=a->id;
    answer.slots[slot]=out(*current,now,true);
    if (slot==1 && previous && previous->revision) answer.slots[0]=out(*previous,now-1,false);
    ++totals.swaps;
    return true;
}

void Cast::geometry(uint32_t id,std::function<rig::Mesh()> read) {
    auto *m=mesh(id);
    if (!m || m->state!=Mesh::State::Studying || m->study) return;
    m->study=std::make_shared<Study>();
    m->since=now;
    worker.post([study=m->study,read=std::move(read),ranges=m->wanted,folder=cache,mail=mail,id] {
        Result r{id,ranges};
        try {
            study->mesh=read();
            study->ranges=ranges;
            study->key=rig::fingerprint(study->mesh)^hash_ranges(ranges);
            rig::Rig known;
            // Slots are looked up without a check from here on, so a file has to match the sections exactly.
            if (rig::load(folder,study->key,known) && known.sections.size()==ranges.size() &&
                std::equal(ranges.begin(),ranges.end(),known.sections.begin(),[](const rig::Range &a,const rig::Section &b) {
                    return a==b.range && b.slots.size()==b.bones.size() && std::all_of(b.slots.begin(),b.slots.end(),[](uint16_t v) {return v<tableBones;});
                })) {
                r.rig=std::make_shared<const rig::Rig>(std::move(known));
                study->over=true;
            } else {
                std::vector<rig::Shape> shapes;
                size_t slots{};
                for (const auto &range:ranges) {
                    shapes.push_back(rig::measure(study->mesh,range));
                    slots+=shapes.back().slots.size();
                    if (!shapes.back().slots.empty() && shapes.back().slots.back().slot>=tableBones) throw std::runtime_error("a section uses more bones than its table holds");
                }
                if (slots<30) throw std::runtime_error("too few bones");
                study->observer=std::make_unique<rig::Observer>(std::move(shapes));
                study->mesh={};
                return;
            }
        } catch (const std::exception &e) {r.why=e.what();study->over=true;}
        std::lock_guard lock(mail->guard);
        mail->results.push_back(std::move(r));
    });
}
void Cast::place(uint32_t actor,const float (&world)[16]) {
    auto *a=member(actor);
    if (!a) return;
    // Rows of an orthogonal frame with a position, or it is not a placement.
    for (const float v:world) if (!std::isfinite(v)) return;
    const auto n=[&](int r) {return std::sqrt(world[r]*world[r]+world[r+1]*world[r+1]+world[r+2]*world[r+2]);};
    if (n(0)<.05f || n(4)<.05f || n(8)<.05f || n(0)>20 || std::abs(world[15]-1)>.01f) return;
    std::memcpy(a->world,world,sizeof world);
    a->placed=true;
}

// Sends the tables of one frame to the worker.
void Cast::sample(Member &a,Mesh &m) {
    std::vector<float> rows;
    rows.reserve(m.wanted.size()*tableFloats);
    for (const auto &range:m.wanted) {
        const Member::Part *p{};
        for (const auto &q:a.parts) if (q.range==range && q.frame==now) p=&q;
        if (!p) return;
        rows.insert(rows.end(),p->table->rows[0].m,p->table->rows[0].m+tableFloats);
    }
    a.sampled=now;
    worker.post([study=m.study,rows=std::move(rows),folder=cache,mail=mail,id=m.id] {
        if (study->over || !study->observer) return;
        std::vector<const float *> tables;
        for (size_t i=0;i<study->ranges.size();++i) tables.push_back(rows.data()+i*tableFloats);
        auto &o=*study->observer;
        o.add(tables);
        const size_t have=o.frames();
        if (have<firstSolve || have<study->solved+solveStep) return;
        study->solved=have;
        Result r{id,study->ranges,nullptr,{},false,have};
        std::string report;
        try {
            auto rig=o.solve(&report);
            rig.mesh=study->key;
            rig::save(folder,rig);
            r.rig=std::make_shared<const rig::Rig>(std::move(rig));
            study->over=true;
        } catch (const rig::Unclear &e) {
            r.why=e.what();
            r.more=have+solveStep<=rig::Observer::capacity;
            study->over=!r.more;
        } catch (const std::exception &e) {
            // A few more poses may help. A thing that is no person must not keep the others waiting.
            r.why=e.what();
            r.more=have<3*solveStep;
            study->over=!r.more;
        }
        if (study->over) study->observer.reset();
        if (study->over && !r.rig) {
            // Numbers only, for whoever wants to know why.
            std::error_code error;
            std::filesystem::create_directories(folder,error);
            std::ofstream(folder/("refused-"+hex(study->key)+".txt"),std::ios::binary)<<r.why<<'\n'<<report;
        }
        std::lock_guard lock(mail->guard);
        mail->results.push_back(std::move(r));
    });
}
void Cast::deliver() {
    std::vector<Result> results;
    {
        std::lock_guard lock(mail->guard);
        results.swap(mail->results);
    }
    for (auto &r:results) {
        auto *m=mesh(r.mesh);
        if (!m) continue;
        m->why=r.why;
        if (r.rig) {
            log("Stage: rig "+hex(r.rig->mesh)+" of mesh "+std::to_string(m->id)+(r.frames?" worked out from "+std::to_string(r.frames)+" frames":" read from the cache")+
                ", "+std::to_string(r.rig->bones.size())+" bones in "+std::to_string(r.rig->sections.size())+" sections, confidence "+std::to_string(int(r.rig->confidence*100))+"%");
            m->models.push_back({std::move(r.ranges),std::move(r.rig)});
            m->state=Mesh::State::Ready;
            m->tries=0;
            ++totals.rigs;
        } else if (r.more) continue;
        else {
            // Another animation may show more. A thing that is no person stays refused.
            log("Stage: mesh "+std::to_string(m->id)+" ("+std::to_string(m->detail)+" indices) refused: "+r.why);
            m->state=m->models.empty()?Mesh::State::Refused:Mesh::State::Ready;
            ++m->tries;
            ++totals.refused;
        }
        m->study.reset();
        m->since=now;
        if (studying==m->id) studying=0;
    }
}
// Picks what to look at next: the most detailed mesh on screen whose sections no rig covers.
void Cast::study() {
    if (auto *m=mesh(studying)) {
        for (const auto &a:members) if (a->mesh==m->id && a->last==now) {
            // Ten poses a second are plenty and leave the worker idle most of the time.
            if (m->study && m->state==Mesh::State::Studying && a->sampled+6<=now) sample(*a,*m);
            break;
        }
        // Gone from the screen, or its buffers never came.
        if (m->last+600<now || (m->state!=Mesh::State::Ready && !m->study && m->since+600<now)) {
            m->state=m->models.empty()?Mesh::State::Fresh:Mesh::State::Ready;
            m->study.reset();
            m->since=now;
            studying=0;
        }
        return;
    }
    Mesh *best{};
    std::vector<rig::Range> wanted;
    for (const auto &[_,m]:meshes) {
        if (m->last!=now || m->window<windowFrames) continue;
        std::vector<rig::Range> steady;
        uint32_t detail{};
        for (const auto &r:m->ranges) if (r.frames*5>=m->window*4) {steady.push_back(r.range);detail+=r.range.count;}
        m->detail=detail;
        const bool covered=std::any_of(m->models.begin(),m->models.end(),[&](const Model &model) {
            return std::all_of(steady.begin(),steady.end(),[&](const rig::Range &r) {return section(model,r)>=0;});
        });
        for (auto &r:m->ranges) r.frames=0;
        m->window=0;
        if (covered && m->state==Mesh::State::Refused) m->state=Mesh::State::Ready;
        if (covered || steady.empty() || detail<leastDetail) continue;
        if (m->state==Mesh::State::Refused && (m->tries>=3 || m->since+patience>now)) continue;
        if (!best || m->tries<best->tries || (m->tries==best->tries && detail>best->detail)) {
            best=m.get();
            wanted=std::move(steady);
        }
    }
    if (!best) return;
    std::sort(wanted.begin(),wanted.end(),[](const auto &a,const auto &b) {return a.first<b.first;});
    best->wanted=std::move(wanted);
    best->state=Mesh::State::Asked;
    best->since=now;
    studying=best->id;
}

void Cast::frame() {
    deliver();
    study();
    std::erase_if(members,[&](const auto &a) {return a->last+staleFrames<now;});
    writes.clear();
    ++now;
    // Buffers come and go with the scenes, and their addresses with them. A mesh that returns finds its rig on disk.
    if (now%512==0) {
        std::erase_if(meshes,[&](const auto &e) {return e.first!=studying && e.second->last+3600<now;});
        std::erase_if(meshOf,[&](const auto &e) {return !meshes.count(e.second);});
    }
    if (now%1024==0 && tables.size()>256) {
        std::erase_if(tables,[&](const auto &t) {
            if (t->frame+4096>now) return false;
            for (const auto &a:members) for (const auto &p:a->parts) if (p.table==t.get()) return false;
            return true;
        });
        index={};
        for (const auto &t:tables) index.insert(t.get());
    }
}

const Cast::Model *Cast::model(const Member &a) const {
    const auto *m=mesh(a.mesh);
    if (m) for (const auto &q:m->models) {
        size_t shown{},known{};
        for (const auto &p:a.parts) if (p.frame+30>now) {++shown;known+=section(q,p.range)>=0;}
        // A mask or a weapon may come later. Half a body is another level of detail.
        if (shown && known*4>=shown*3) return &q;
    }
    return nullptr;
}
std::shared_ptr<const rig::Rig> Cast::shape(uint32_t actor) const {
    const auto *a=member(actor);
    const auto *known=a?model(*a):nullptr;
    return known?known->rig:nullptr;
}
std::vector<Cast::Actor> Cast::actors(bool all) const {
    std::vector<Actor> list;
    for (const auto &a:members) {
        const auto *m=mesh(a->mesh);
        if (!m) continue;
        Actor out;
        out.id=a->id;
        out.absent=now>a->last?now-a->last-1:0;
        for (const auto &p:a->parts) if (p.frame+30>now) out.detail+=p.range.count;
        const auto *known=model(*a);
        if (known) {out.rig=known->rig->mesh;out.confidence=known->rig->confidence;}
        else if (!all) continue;
        out.placed=a->placed;
        out.dancing=a->dancer!=nullptr;
        std::memcpy(out.world,a->world,sizeof out.world);
        using S=Mesh::State;
        out.state=known?"ready":m->state==S::Refused?"refused: "+m->why:m->state==S::Studying || m->state==S::Asked?"studying"+(m->why.empty()?std::string{}:": "+m->why):"waiting";
        list.push_back(std::move(out));
    }
    std::stable_sort(list.begin(),list.end(),[](const Actor &a,const Actor &b) {return a.detail>b.detail;});
    return list;
}
bool Cast::where(uint32_t actor,Actor &out) const {
    const auto *a=member(actor);
    if (!a || !a->placed) return false;
    out.id=actor;
    out.placed=true;
    std::memcpy(out.world,a->world,sizeof out.world);
    return true;
}
bool Cast::seen(uint32_t actor,uint32_t frames) const {
    const auto *a=member(actor);
    return a && a->last+frames+1>=now;
}
rig::Dancer *Cast::dancer(uint32_t actor) {
    auto *a=member(actor);
    return a?a->dancer.get():nullptr;
}
rig::Dancer *Cast::engage(uint32_t actor,const motion::Skeleton &source,std::string &why) {
    auto *a=member(actor);
    if (!a) {why="the character is gone";return nullptr;}
    auto *m=mesh(a->mesh);
    if (!m) {why="the character is gone";return nullptr;}
    a->model=-1;
    size_t most=0;
    for (size_t i=0;i<m->models.size();++i) {
        size_t known{};
        for (const auto &p:a->parts) known+=section(m->models[i],p.range)>=0;
        if (known>most) {most=known;a->model=int(i);}
    }
    if (a->model<0) {why="the skeleton of the character is not known yet";return nullptr;}
    try {a->dancer=std::make_unique<rig::Dancer>(m->models[size_t(a->model)].rig,source);}
    catch (const std::exception &e) {
        why=e.what();
        a->model=-1;
        return nullptr;
    }
    return a->dancer.get();
}
void Cast::release(uint32_t actor) {
    if (auto *a=member(actor)) {
        a->dancer.reset();
        a->model=-1;
    }
}
}
