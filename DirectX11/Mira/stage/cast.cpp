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
constexpr uint32_t looseFrames=600;     // for which an object does not stand for a character after it came with two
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

Cast::Table *Cast::table(const void *id) {
    if (auto *t=find(id)) return t;
    if (idle.empty()) tables.push_back(std::make_unique<Table>());
    else {
        tables.push_back(std::move(idle.back()));
        idle.pop_back();
    }
    auto *t=tables.back().get();
    t->id=id;
    index.insert(t);
    return t;
}
float *Cast::write(const void *id) {
    if (!id) return nullptr;
    auto *t=table(id);
    if (!t->rows) t->rows=std::make_unique<rig::Affine[]>(tableBones);
    return t->rows[0].m;
}
// What a draw shows for the first time in a frame counts as written then.
Cast::Table *Cast::meet(const void *id) {
    auto *t=table(id);
    if (t->frame!=now) {
        t->revision=++revisions;
        t->frame=now;
        ++totals.tables;
    }
    return t;
}
bool Cast::read(Table &t,uint32_t bones) {
    if (!load || (t.read==t.revision && t.bones>=bones)) return true;
    if (!t.rows) t.rows=std::make_unique<rig::Affine[]>(tableBones);
    if (!load(t.id,t.rows[0].m,bones)) return false;
    t.read=t.revision;
    t.bones=bones;
    return true;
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

const Cast::Model *Cast::covers(const Mesh &m,const rig::Range &range) {
    for (const auto &model:m.models) if (section(model,range)>=0) return &model;
    return nullptr;
}
// 1 when a table of this section fits what the character showed in this frame, -1 when it does not, 0 when nothing tells.
int Cast::agrees(const Model &model,int s,const Table &t,const Member &a) const {
    const auto &mine=model.rig->sections[size_t(s)];
    int found=0;
    for (const auto &p:a.parts) {
        if (p.frame!=now || !p.table || p.table==&t || !p.table->rows || p.table->read!=p.table->revision) continue;
        const int other=section(model,p.range);
        if (other<0 || p.table->bones<bones(model,other)) continue;
        const auto &theirs=model.rig->sections[size_t(other)];
        // Both list their bones in the order of the skeleton.
        for (size_t i=0,k=0;i<mine.bones.size() && k<theirs.bones.size();) {
            if (mine.bones[i]!=theirs.bones[k]) {++(mine.bones[i]<theirs.bones[k]?i:k);continue;}
            if (std::memcmp(t.rows[mine.slots[i]].m,p.table->rows[theirs.slots[k]].m,sizeof(rig::Affine))) return -1;
            found=1;
            ++i;
            ++k;
        }
    }
    return found;
}
uint32_t Cast::bones(const Model &model,int section) {
    const auto &slots=model.rig->sections[size_t(section)].slots;
    return slots.empty()?0:slots.back()+1u;
}

// The one of last frame in the nearest pose, for tables that come without a predecessor.
Cast::Member *Cast::nearest(const Table &t,const Mesh &m,const rig::Range &range) const {
    constexpr size_t few=8;
    constexpr float same=.01f;
    const auto part=[&](const Member &a) -> const Member::Part * {
        for (const auto &p:a.parts) if (p.range==range) return &p;
        return nullptr;
    };
    struct Near {Member *a;float away;uint32_t order;};
    std::vector<Near> all;
    float least=60;
    for (const auto &a:members) if (a->mesh==m.id && a->last!=now) if (const auto *p=part(*a);p && p->table && p->table->rows) {
        float sum{};
        for (size_t b=0;b<few;++b) {
            const auto *x=p->table->rows[b].m,*y=t.rows[b].m;
            sum+=(std::abs(x[3]-y[3])+std::abs(x[7]-y[7])+std::abs(x[11]-y[11]))/few;
        }
        if (sum>=least+same) continue;
        least=std::min(least,sum);
        all.push_back({a.get(),sum,p->order});
    }
    std::erase_if(all,[&](const Near &n) {return n.away>least+same;});
    if (all.empty()) return nullptr;
    // A double has the very same pose in every frame. What tells it apart is the order in which the game fills its tables.
    size_t used=24;
    for (const auto &q:m.models) if (const int s=section(q,range);s>=0) used=std::max(size_t(bones(q,s)),few);
    const auto alike=[&](const Table &x,const Table &y) {return !std::memcmp(x.rows.get(),y.rows.get(),used*sizeof(rig::Affine));};
    const auto gap=[](uint32_t x,uint32_t y) {return x>y?x-y:y-x;};
    std::vector<uint32_t> here;
    for (const auto *w:writes) if (w==&t || (w->rows && alike(*w,t))) here.push_back(w->order);
    if (const auto mine=std::find(here.begin(),here.end(),t.order);here.size()>1 && mine!=here.end()) {
        std::vector<std::pair<uint32_t,Member *>> before;
        const auto &pose=*part(*all[0].a)->table;
        for (const auto &a:members) if (a->mesh==m.id) if (const auto *p=part(*a)) {
            const bool drawn=p->frame==now;
            const auto *table=drawn?p->lastTable:p->table;
            if ((drawn?p->lastFrame:p->frame)+1==now && table && table->rows && alike(*table,pose)) before.push_back({drawn?p->lastOrder:p->order,a.get()});
        }
        // As many as there were: everybody keeps the rank, also when somebody in front of them has gone.
        if (before.size()==here.size()) {
            std::sort(before.begin(),before.end());
            return before[size_t(mine-here.begin())].second;
        }
        // One more: it is not taken for somebody whose own table is filled where that always was.
        std::erase_if(all,[&](const Near &n) {return std::any_of(here.begin(),here.end(),[&](uint32_t o) {return gap(o,n.order)<gap(t.order,n.order);});});
        if (all.empty()) return nullptr;
    }
    return std::min_element(all.begin(),all.end(),[&](const Near &x,const Near &y) {return gap(x.order,t.order)<gap(y.order,t.order);})->a;
}

// Which character this draw belongs to. The game keeps last frame's table bound beside the current one, so a section
// leads back to the character that used that table then. That holds for any number of copies of one character.
Cast::Member &Cast::resolve(Table &t,const Table *previous,Mesh &m,const Draw &d,uint32_t &looked) {
    Member *found{};
    const auto part=[&](Member &a) -> Member::Part * {
        for (auto &p:a.parts) if (p.range==d.range) return &p;
        return nullptr;
    };
    const auto free=[&](Member &a) {const auto *p=part(a);return !p || p->frame!=now || p->table==&t;};
    // Doubles have the same bones, so a table can lead to the wrong one of them. What places a character in the world is
    // its own, if the game has one for all of its sections.
    bool tells{};
    if (d.object && !d.world && std::count_if(members.begin(),members.end(),[&](const auto &a) {return a->mesh==m.id && a->last+4>=now;})>1) {
        Member *sharing{};
        for (const auto &a:members) if (a->mesh==m.id && a->object==d.object && a->objectFrame==now) {sharing=a.get();break;}
        if (sharing && !free(*sharing)) m.loose=now+looseFrames;
        tells=m.solid && m.loose<now;
        if (tells) found=sharing;
    }
    const auto other=[&](const Member &a) {return tells && a.objectFrame==now && a.object!=d.object;};
    if (!found && previous && previous!=&t && previous->resolved==previous->revision && previous->mesh==m.id && previous->range==d.range)
        if (auto *a=member(previous->actor);a && free(*a) && !other(*a)) found=a;
    if (!found && !load) {
        // The same table as before: a character whose bones stood still, or one with tables of its own.
        if (t.resolved && (t.resolved==t.revision || t.shown+2>=now) && t.mesh==m.id && t.range==d.range)
            if (auto *a=member(t.actor);a && a->last+2>=now && free(*a) && !other(*a)) found=a;
    }
    if (!found && d.world) {
        // The sections of one character have one placement, and it stands near where it stood.
        struct Candidate {Member *a;float away;};
        std::vector<Candidate> candidates,others;
        int close=0;
        for (const auto &a:members) if (a->mesh==m.id) {
            const float x=a->world[12]-d.world[12],y=a->world[13]-d.world[13],z=a->world[14]-d.world[14],away=std::sqrt(x*x+y*y+z*z);
            close+=away<50 && a->last+4>=now;
            // One that dances stands still, or nearly so. A double that comes into view beside it must not take the dance.
            if (a->last!=now) {if (a->placed && away<(a->dancer?50+2*a->step:200)) others.push_back({a.get(),away});}
            else if (!std::memcmp(a->world,d.world,sizeof a->world) && free(*a)) candidates.push_back({a.get(),0});
        }
        // Who is there already comes first.
        candidates.insert(candidates.end(),others.begin(),others.end());
        const auto less=[](const Candidate &a,const Candidate &b) {return a.away<b.away;};
        std::stable_sort(candidates.begin(),candidates.end(),less);
        constexpr float sure=1e6f;
        // A character and the images it leaves behind may stand in one place. Then every table of theirs is read, to
        // tell them apart now and in the next frame.
        if (const auto *model=close>1?covers(m,d.range):nullptr) {
            const int s=section(*model,d.range);
            looked=std::max(bones(*model,s),1u);
            const bool shown=read(t,looked);
            rig::Affine before[16];
            const uint32_t few=std::min<uint32_t>(looked,uint32_t(std::size(before)));
            const bool linked=d.slots[1] && d.slots[0] && load && load(d.slots[0],before[0].m,few);
            for (auto &n:candidates) {
                // The bones it shares with the sections drawn so far are the same to the last bit.
                if (const int same=shown?agrees(*model,s,t,*n.a):0) {n.away+=same>0?-sure:sure;continue;}
                const auto *p=part(*n.a);
                if (!shown || !p || !p->table || !p->table->rows || p->table->read!=p->table->revision || p->table->bones<looked) {n.away+=5;continue;}
                // So is the table of the last frame. Without that one the nearest pose has to do.
                if (linked && !std::memcmp(p->table->rows.get(),before,few*sizeof(rig::Affine))) {n.away-=sure/2;continue;}
                if (linked) n.away+=10;
                for (size_t b=0;b<looked;++b) for (const int k:{3,7,11}) n.away+=std::abs(p->table->rows[b].m[k]-t.rows[b].m[k])/float(looked);
            }
            std::stable_sort(candidates.begin(),candidates.end(),less);
        }
        if (!candidates.empty() && candidates[0].away<sure/2) found=candidates[0].a;
    }
    if (!found && d.object) for (const auto &a:members) if (a->mesh==m.id && a->object==d.object && a->objectFrame==now && free(*a)) {found=a.get();break;}
    if (!found && !d.world) {
        // The sections of one character are written one after the other.
        uint32_t least=uint32_t(m.ranges.size())+1;
        for (const auto &a:members) if (a->mesh==m.id && a->last==now && free(*a) && !other(*a))
            for (const auto &p:a->parts) if (p.frame==now && p.table->frame==t.frame) {
                const uint32_t gap=p.order>t.order?p.order-t.order:t.order-p.order;
                if (gap<least) {least=gap;found=a.get();}
            }
    }
    if (!found && !d.world) if (auto *a=nearest(t,m,d.range);a && free(*a) && !other(*a)) found=a;
    if (!found) {
        members.push_back(std::make_unique<Member>());
        found=members.back().get();
        found->id=nextActor++;
        found->mesh=m.id;
    }
    if (d.object && !d.world && found->object==d.object && found->objectFrame==now)
        m.solid=m.solid || std::any_of(found->parts.begin(),found->parts.end(),[&](const auto &q) {return q.frame==now && !(q.range==d.range);});
    auto *p=part(*found);
    if (!p) {found->parts.push_back({d.range});p=&found->parts.back();}
    if (p->frame!=now) {p->lastFrame=p->frame;p->lastOrder=p->order;p->lastTable=p->table;}
    p->table=&t;
    p->revision=t.revision;
    p->frame=now;
    p->order=t.order;
    if (d.world && found->last!=now) {
        float world[16];
        std::memcpy(world,d.world,sizeof world);
        found->step=found->placed?std::hypot(world[12]-found->world[12],world[13]-found->world[13],world[14]-found->world[14]):0;
        std::memcpy(found->world,world,sizeof world);
        found->placed=false;
        place(found->id,world);
    }
    found->last=now;
    if (d.object) {found->object=d.object;found->objectFrame=now;}
    t.resolved=t.revision;
    t.shown=now;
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
        if (!p || p==own || !p->table) continue;
        const Table *t{};
        if (p->frame==now && p->table->frame==first.frame) t=p->table;
        else if (first.frame!=now && p->table->revision==p->revision) t=p->table; // nothing was written this frame
        else if (own && p->frame && p->frame==own->lastFrame) {
            // The order of the writes stays the same from frame to frame.
            const int64_t at=int64_t(own->order)+p->order-own->lastOrder;
            if (at>=0 && size_t(at)<writes.size()) t=writes[size_t(at)];
        }
        if (t && t->rows && (!load || t->read==t->revision) && a.dancer->agrees(s,t->rows[0].m)) a.dancer->see(s,t->rows[0].m);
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
    const bool swapped=perform(d,answer);
    return (statues.busy() && stand(d,answer)) || swapped;
}
// What the section was shown with in the frame that is kept, in place of the game's bones or a dancer's.
bool Cast::stand(const Draw &d,Answer &answer) {
    const int slot=load?(d.slots[1]?1:0):(find(d.slots[1])?1:0);
    auto *current=d.slots[slot]?find(d.slots[slot]):nullptr;
    if (!current || !current->revision || current->resolved!=current->revision || !(current->range==d.range)) return false;
    const auto *p=statues.find(current->actor,d.range);
    if (!p) {
        if (!statues.takes(current->actor,now)) return false;
        const auto &shown=answer.slots[slot];
        if (!shown.id && !read(*current,tableBones)) return false;
        outputs+=2;
        statues.keep(current->actor,d.range,now,outputs-1,outputs,shown.id?shown.rows:current->rows[0].m,shown.id?shown.bones:uint32_t(tableBones));
        return false;
    }
    if (p->taken==now) return false;
    if (statues.still()) answer.slots[slot]={p->rows[0].m,p->id,p->bones};
    // The last frame showed it as well, this one or the first one after it.
    const auto *previous=slot?find(d.slots[0]):nullptr;
    if (slot && d.slots[0] && (load || (previous && previous->revision))) answer.slots[0]={p->rows[0].m,p->before,p->bones};
    else if (!statues.still()) return false;
    answer.actor=current->actor;
    ++totals.swaps;
    return true;
}
bool Cast::perform(const Draw &d,Answer &answer) {
    answer={};
    if (!d.range.count) return false;
    int slot=1;
    Table *current,*previous{};
    if (load) {
        slot=d.slots[1]?1:0;
        if (!d.slots[slot] || !d.world) return false;
        current=meet(d.slots[slot]);
        // Older ones may hold anything by now.
        if (slot && d.slots[0]) if (previous=find(d.slots[0]);previous && previous->frame+1!=now) previous=nullptr;
    } else {
        current=find(d.slots[1]);
        if (current) previous=find(d.slots[0]);
        else {
            current=find(d.slots[0]);
            slot=0;
        }
    }
    if (!current || !current->revision) return false;
    ++totals.draws;
    Mesh *m{};
    Member *a{};
    if (current->resolved==current->revision && current->range==d.range && (a=member(current->actor)) && a->last==now) m=mesh(a->mesh);
    if (!m || m->vertices!=d.vertices || m->indices!=d.indices) {
        m=mesh(d.vertices,d.indices);
        a=&resolve(*current,previous,*m,d,answer.looked);
        if (m->last!=now) {m->last=now;++m->window;}
        auto it=std::find_if(m->ranges.begin(),m->ranges.end(),[&](const auto &r) {return r.range==d.range;});
        if (it==m->ranges.end()) {m->ranges.push_back({d.range});it=m->ranges.end()-1;}
        if (it->last!=now) {it->last=now;++it->frames;}
    }
    if (m->state==Mesh::State::Asked) {answer.fetch=m->id;m->state=Mesh::State::Studying;}
    if (d.object && (a->dancer || a->id==watched || surveyed) && a->located+16<now) {answer.locate=a->id;a->located=now;}
    if (load && m->study && m->state==Mesh::State::Studying && a->sampled+6<=now && std::find(m->wanted.begin(),m->wanted.end(),d.range)!=m->wanted.end()) {
        answer.looked=tableBones;
        read(*current,tableBones);
    }
    if (!a->dancer) return answer.fetch || answer.locate;
    const auto &model=m->models[size_t(a->model)];
    const int s=section(model,d.range);
    if (s<0) return answer.fetch || answer.locate;
    const uint32_t used=bones(model,s);
    if (load) {
        answer.looked=std::max(answer.looked,used);
        if (!used || !read(*current,used)) return answer.fetch;
        // Its tables only turn up as they are drawn. The first frame collects them, for the pose the dance starts from.
        if (a->engaged==now) {
            a->dancer->see(size_t(s),current->rows[0].m);
            return answer.fetch;
        }
    }
    const auto out=[&](Table &t,uint32_t pose,bool latest) -> Swap {
        auto &o=t.out[pose&1];
        if (o.pose!=pose || o.revision!=t.revision || o.section!=s) {
            if (!o.rows) o.rows=std::make_unique<rig::Affine[]>(tableBones);
            std::memcpy(o.rows.get(),t.rows.get(),load?used*sizeof(rig::Affine):tableBytes);
            if (latest) a->dancer->table(size_t(s),t.rows[0].m,o.rows[0].m);
            else a->dancer->before(size_t(s),t.rows[0].m,o.rows[0].m);
            o.pose=pose;
            o.section=s;
            o.revision=t.revision;
            o.id=++outputs;
        }
        return {o.rows[0].m,o.id,used};
    };
    if (a->gathered!=now) gather(*a,*current,model);
    answer.actor=a->id;
    answer.slots[slot]=out(*current,now,true);
    if (load && slot==1 && d.slots[0]) {
        // What this section was shown with last frame, whatever the game keeps in the other slot.
        for (const auto &p:a->parts) if (p.range==d.range && p.lastTable && p.lastFrame+1==now)
            if (const auto &o=p.lastTable->out[(now-1)&1];o.rows && o.pose==now-1 && o.section==s) answer.slots[0]={o.rows[0].m,o.id,used};
        if (!answer.slots[0].id) answer.slots[0]=out(*current,now-1,false);
    } else if (slot==1 && previous && previous->revision) answer.slots[0]=out(*previous,now-1,false);
    ++totals.swaps;
    return true;
}

std::vector<rig::Range> Cast::wanted(uint32_t id) const {
    const auto *m=mesh(id);
    return m?m->wanted:std::vector<rig::Range>{};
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
        if (!p || (load && (p->table->read!=p->table->revision || p->table->bones<tableBones))) return;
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

void Cast::frame(bool studies) {
    deliver();
    if (studies) study();
    std::erase_if(members,[&](const auto &a) {return a->last+staleFrames<now;});
    writes.clear();
    ++now;
    statues.step(now,[&](uint32_t id) {return member(id)!=nullptr;});
    if (load && tables.size()>manyTables) sweep();
    // Buffers come and go with the scenes, and their addresses with them. A mesh that returns finds its rig on disk.
    if (now%512==0) {
        std::erase_if(meshes,[&](const auto &e) {return e.first!=studying && e.second->last+3600<now;});
        std::erase_if(meshOf,[&](const auto &e) {return !meshes.count(e.second);});
    }
    if (!load && now%1024==0 && tables.size()>256) {
        std::erase_if(tables,[&](const auto &t) {
            if (t->frame+4096>now) return false;
            for (const auto &a:members) for (const auto &p:a->parts) if (p.table==t.get()) return false;
            return true;
        });
        index={};
        for (const auto &t:tables) index.insert(t.get());
    }
}

// Addresses change from frame to frame, and a table is large.
void Cast::sweep() {
    const auto old=[&](uint32_t frame) {return frame+4<now;};
    for (const auto &a:members) for (auto &p:a->parts) if (old(p.frame)) p.table=p.lastTable=nullptr;
    size_t kept=0;
    index={};
    for (auto &t:tables) {
        if (!old(t->frame)) {
            index.insert(t.get());
            if (&t!=&tables[kept]) std::swap(t,tables[kept]);
            ++kept;
        } else {
            t->resolved=0;
            for (auto &o:t->out) o.pose=~0u;
        }
    }
    for (size_t i=kept;i<tables.size();++i) idle.push_back(std::move(tables[i]));
    tables.resize(kept);
    manyTables=std::max<size_t>(256,2*kept);
    idle.resize(std::min(idle.size(),kept));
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
    a->engaged=now;
    return a->dancer.get();
}
void Cast::release(uint32_t actor) {
    if (auto *a=member(actor)) {
        a->dancer.reset();
        a->model=-1;
    }
}
}
