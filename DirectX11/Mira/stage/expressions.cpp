#include "expressions.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace mira::stage {
namespace {
constexpr float least=.02f;              // centimetres a vertex has to move to count
enum Name {Blink,Smile,Wink,WinkRight,Wink2,Wink2Right,Wide,Narrow,A,I,U,E,O,MouthSmile,MouthSad,BrowAngry,BrowSad,BrowUp,BrowDown,NameCount};
constexpr std::string_view blink[]={"まばたき","瞬き","まばたき２","まばたき2","ﾏﾊﾞﾀｷ","はぅ","なごみ","Blink","blink"},smile[]={"笑い","笑い２","笑い2","笑顔","ﾜﾗｲ","Smile"},
    wink[]={"ウィンク","ｳｨﾝｸ","ウインク"},winkRight[]={"ウィンク右","ｳｨﾝｸ右","ウインク右"},
    wink2[]={"ウィンク２","ウィンク2","ｳｨﾝｸ２","ｳｨﾝｸ2"},wink2Right[]={"ウィンク２右","ウィンク2右","ｳｨﾝｸ２右","ｳｨﾝｸ2右","ウィンク右２","ｳｨﾝｸ右２"},
    wide[]={"びっくり","ﾋﾞｯｸﾘ","驚き"},narrow[]={"じと目","ジト目","じーっ","ｼﾞﾄ目"},
    a[]={"あ","あ２","あ2","ワ","ああ"},i[]={"い","口横広げ","い２"},u[]={"う","う２"},e[]={"え","え２"},o[]={"お","お２","お2"},
    mouthSmile[]={"にやり","にっこり","にやり２","口角上げ"},mouthSad[]={"口角下げ","む","むっ","∧"},
    angry[]={"怒り","真面目","怒り眉"},sad[]={"困る","悲しい","困り眉"},up[]={"上"},down[]={"下"};
constexpr std::span<const std::string_view> names[NameCount]={blink,smile,wink,winkRight,wink2,wink2Right,wide,narrow,a,i,u,e,o,mouthSmile,mouthSad,angry,sad,up,down};

// A value in a list where each has a weight.
struct Weighted {float value{},weight{};};
float quantile(std::vector<Weighted> list,float share) {
    if (list.empty()) return 0;
    std::sort(list.begin(),list.end(),[](const Weighted &x,const Weighted &y) {return x.value<y.value;});
    float all{};
    for (const auto &w:list) all+=w.weight;
    float sum{};
    for (const auto &w:list) if ((sum+=w.weight)>=all*share) return w.value;
    return list.back().value;
}
struct Mean {
    double sum{},weight{};
    void add(float v,float w=1) {sum+=double(v)*w;weight+=w;}
    float value() const {return weight>0?float(sum/weight):0;}
    bool any() const {return weight>0;}
};
// How well a value fits one it should have.
float fits(float v,float want,float slack) {const float x=(v-want)/slack;return std::exp(-.5f*x*x);}
float above(float v,float from,float to) {const float t=std::clamp((v-from)/(to-from),0.f,1.f);return t*t*(3-2*t);}

struct Point {float u{},v{},w{},du{},dv{},dw{};};   // to the right, up, ahead
// What a key does to one eye or brow.
struct Lid {
    float size{};                        // the largest move
    float middle{};                      // the height of what moves, or of what falls, which for a closing eye is the upper lid
    float fall{},rise{};                 // of what moves most
    float closes{};                      // how far what is above and what is below come together
    bool opens{};                        // or whether they go apart
    float arch{};                        // of the closed line: above 0 when its middle is higher than its ends
    float inner{},outer{};               // how far the ends of it go up
    float share{};                       // of the key's work that is done here
};
// How a line is bent: half the height of its middle over its ends for a line of this width, 0 for a straight one.
float arch_of(const std::vector<Point> &points,float moved,float from,float to) {
    const float middle=(from+to)*.5f,reach=std::max((to-from)*.5f,.05f);
    double s[5]{},t[3]{};
    for (const auto &p:points) if (std::abs(p.dv)>moved) {
        const double x=(std::abs(p.u)-middle)/reach,y=p.v+p.dv;
        if (std::abs(x)>1.2) continue;
        double power=1;
        for (int i=0;i<5;++i) {s[i]+=power;if (i<3) t[i]+=power*y;power*=x;}
    }
    // Least squares for c0 + c1 x + c2 x^2, of which only the last counts.
    const double det=s[0]*(s[2]*s[4]-s[3]*s[3])-s[1]*(s[1]*s[4]-s[3]*s[2])+s[2]*(s[1]*s[3]-s[2]*s[2]);
    if (s[0]<5 || std::abs(det)<1e-6) return 0;
    const double c2=(s[0]*(s[2]*t[2]-t[1]*s[3])-s[1]*(s[1]*t[2]-t[1]*s[2])+t[0]*(s[1]*s[3]-s[2]*s[2]))/det;
    return float(-c2*.5/reach);
}
struct Lips {
    float opens{},widens{},corners{},ends{},lopsided{};
    float alone=1;                       // 0 when the eyes move as well
    float share{};
};
}

Exclusive exclusive(std::string_view name) {
    for (int n=0;n<NameCount;++n) if (std::find(names[n].begin(),names[n].end(),name)!=names[n].end())
        return n<=Wink2Right || n==Narrow?Exclusive::Lids:n>=A && n<=O?Exclusive::Lips:Exclusive::None;
    return Exclusive::None;
}
std::span<const std::string_view> same_expression(std::string_view name) {
    for (const auto &list:names) if (std::find(list.begin(),list.end(),name)!=list.end()) return list;
    return {};
}

std::vector<Guess> guess_expressions(const FaceShape &s) {
    std::vector<std::vector<Point>> keys(127);
    const float center=dot(s.head,s.right);
    for (size_t k=0;k+1<s.places.size();++k) for (size_t n=s.places[k];n<std::min<size_t>(s.places[k+1],std::min(s.vertices.size(),s.moves.size()));++n) {
        const auto &d=s.moves[n];
        if (s.vertices[n]>=s.positions.size() || !(dot(d,d)>least*least) || dot(d,d)>400) continue;
        const auto p=s.positions[s.vertices[n]];
        // Only the face: what moves behind or below the head has to do with something else.
        const Point q{dot(p,s.right)-center,p.z-s.head.z,dot(p-s.head,s.front),dot(d,s.right),d.z,dot(d,s.front)};
        if (q.v>-4 && q.w>-2 && std::abs(q.u)<14 && q.v<30) keys[k].push_back(q);
    }
    for (auto &k:keys) if (k.size()<4) k.clear();

    // The two heights at which a face moves: mouth and eyes.
    std::vector<Weighted> heights;
    for (const auto &k:keys) {
        // Every key counts the same, whatever its number of vertices.
        float work{};
        for (const auto &p:k) work+=p.dv*p.dv+p.du*p.du;
        if (work>0) for (const auto &p:k) heights.push_back({p.v,(p.dv*p.dv+p.du*p.du)/work});
    }
    if (heights.size()<16) return {};
    float low=quantile(heights,.1f),high=quantile(heights,.9f);
    if (high-low<1.5f) return {};
    for (int step=0;step<20;++step) {
        Mean below,over;
        for (const auto &h:heights) (std::abs(h.value-low)<std::abs(h.value-high)?below:over).add(h.value,h.weight);
        if (!below.any() || !over.any()) break;
        low=below.value();high=over.value();
    }
    const float between=(low+high)*.5f,size=high-low;
    if (size<2.5f || size>16) return {}; // not a face with a mouth and eyes

    // The line between the lips is where what is above goes away from what is below, in the keys that open them.
    struct Gap {float opens{},line{};};
    std::array<Gap,127> gaps{};
    std::vector<Weighted> lines,across;
    for (size_t k=0;k<keys.size();++k) {
        std::vector<Point> centre;
        for (const auto &p:keys[k]) if (p.v<between && std::abs(p.u)<.12f*size) centre.push_back(p);
        std::sort(centre.begin(),centre.end(),[](const Point &x,const Point &y) {return x.v<y.v;});
        std::vector<double> sum(centre.size()+1);
        for (size_t n=0;n<centre.size();++n) sum[n+1]=sum[n]+centre[n].dv;
        for (size_t n=2;n+2<=centre.size();++n)
            if (const float o=float((sum.back()-sum[n])/double(centre.size()-n)-sum[n]/double(n));o>gaps[k].opens) gaps[k]={o,(centre[n-1].v+centre[n].v)*.5f};
        if (gaps[k].opens>.04f*size) lines.push_back({gaps[k].line,gaps[k].opens});
    }
    const float line=lines.empty()?low:quantile(lines,.5f);
    const auto lip=[&](const Point &p) {return std::abs(p.v-line)<.16f*size;};
    for (const auto &k:keys) for (const auto &p:k) if (lip(p) && std::abs(p.u)<.6f*size) across.push_back({std::abs(p.u),1});
    const float half=std::max(quantile(across,.95f),.1f*size);

    std::array<Lid,127> lids[2]{};       // left, right
    std::array<Lips,127> lips{};
    for (size_t k=0;k<keys.size();++k) {
        const auto &points=keys[k];
        if (points.empty()) continue;
        float work[3]{},all{};           // left eye, right eye, mouth
        const auto of=[&](const Point &p) {return p.v<between?2:p.u<0?0:1;};
        for (const auto &p:points) {const float w=p.du*p.du+p.dv*p.dv+p.dw*p.dw;work[of(p)]+=w;all+=w;}
        for (const int side:{0,1}) {
            auto &l=lids[side][k];
            l.share=work[side]/all;
            if (l.share<.02f) continue;
            std::vector<Point> mine;
            for (const auto &p:points) if (of(p)==side) {mine.push_back(p);l.size=std::max(l.size,std::sqrt(p.du*p.du+p.dv*p.dv));}
            std::erase_if(mine,[&](const Point &p) {return p.du*p.du+p.dv*p.dv<.01f*l.size*l.size;});
            if (mine.size()<4) {l={};continue;}
            std::vector<Weighted> falls;
            Mean middle,falling,rising;
            for (const auto &p:mine) {
                const float w=std::sqrt(p.du*p.du+p.dv*p.dv);
                falls.push_back({p.dv,w});
                middle.add(p.v,w);
                (p.dv<0?falling:rising).add(p.v,std::abs(p.dv));
            }
            l.opens=rising.any() && falling.any() && rising.value()>falling.value()+.02f*size;
            l.middle=!l.opens && falling.any() && falling.weight>.2*rising.weight?falling.value():middle.value();
            l.fall=std::max(-quantile(falls,.15f),0.f);
            l.rise=std::max(quantile(falls,.85f),0.f);
            const bool under=rising.any() && falling.any() && rising.value()<falling.value()-.02f*size;
            l.closes=l.fall+(under?l.rise:0);
            // The line of what moved most, where it ends.
            std::vector<Weighted> wide;
            for (const auto &p:mine) if (std::abs(p.dv)>.4f*std::max(l.fall,l.rise)) wide.push_back({std::abs(p.u),1});
            l.arch=arch_of(mine,.3f*std::max(l.fall,l.rise),quantile(wide,.02f),quantile(wide,.98f));
            std::vector<Weighted> whole;
            for (const auto &p:mine) whole.push_back({std::abs(p.u),1});
            const float from=quantile(whole,.05f),to=quantile(whole,.95f),third=(to-from)/3;
            Mean inner,outer;
            for (const auto &p:mine) {
                const float x=std::abs(p.u);
                if (x<from+third) inner.add(p.dv);
                if (x>to-third) outer.add(p.dv);
            }
            l.inner=inner.value();l.outer=outer.value();
        }
        auto &m=lips[k];
        m.share=work[2]/all;
        if (m.share<.02f) continue;
        Mean corner[2],centreUp;
        double spread{},reach{};
        for (const auto &p:points) if (lip(p) && std::abs(p.u)<1.1f*half) {
            spread+=double(p.u)*p.du;
            reach+=double(p.u)*p.u;
            if (std::abs(p.u)<.4f*half) centreUp.add(p.dv);
            else if (std::abs(p.u)>.75f*half) corner[p.u<0?0:1].add(p.dv);
        }
        m.widens=reach>0?float(spread/reach):0;
        m.opens=gaps[k].opens/size;
        // Where the lips stay together the corners count against their middle.
        const float middle=m.opens>.05f?0:centreUp.value();
        m.corners=((corner[0].value()+corner[1].value())*.5f-middle)/size;
        m.lopsided=std::abs(corner[0].value()-corner[1].value())/size;
        m.ends=corner[0].any() && corner[1].any()?(corner[0].value()+corner[1].value())*.5f/size:0;
    }

    std::vector<Guess> found;
    const auto tell=[&](Name what,std::vector<Guess::Key> with,float confidence) {
        if (confidence>.15f) found.push_back({std::string(names[what][0]),std::move(with),std::min(confidence,1.f)});
    };
    // The eyes. How far an eye closes shows in the keys that close it most.
    float closes[2]{},eye[2]{};
    for (const int side:{0,1}) {
        for (const auto &l:lids[side]) if (l.share>.3f) closes[side]=std::max(closes[side],l.closes);
        Mean at;
        for (const auto &l:lids[side]) if (l.share>.3f && l.closes>.8f*closes[side]) at.add(l.middle);
        eye[side]=at.any()?at.value():high;
    }
    // What else a key moves. Whole faces in one key are not what a motion asks for.
    struct Else {float lid[2]{},brow[2]{},mouth{};};
    std::array<Else,127> others{};
    for (size_t k=0;k<keys.size();++k) for (const auto &p:keys[k]) {
        auto &o=others[k];
        const float moved=std::sqrt(p.du*p.du+p.dv*p.dv);
        if (p.v<between) {o.mouth=std::max(o.mouth,moved/size);continue;}
        const int side=p.u<0?0:1;
        if (!(closes[side]>0)) continue;
        auto &to=p.v>eye[side]+.4f*closes[side]?o.brow[side]:o.lid[side];
        to=std::max(to,moved/closes[side]);
    }
    const auto quiet=[](float moves,float may) {return above(2*may-moves,0,may);};
    const auto score_lid=[&](Name what,int side,size_t k) -> float {
        const auto &l=lids[side][k];
        if (!(l.size>0)) return 0;
        const float c=closes[side];
        if (!(c>.1f*size)) return 0; // nothing closes this eye
        const float shut=above(l.closes/c,.6f,.78f),tilt=(l.inner-l.outer)/size,high=(l.middle-eye[side])/c;
        // A brow lies above the eye, and does not come near to what closes it.
        const auto &o=others[k];
        const float alone=quiet(o.mouth,.035f),strong=.9f+.1f*above(l.size/size,.02f,.15f);
        const float brow=above(high,.25f,.45f)*above(l.size/size,.01f,.04f)*quiet(o.lid[side],.12f)*alone*strong,lid=above(.45f-std::abs(high),0,.2f)*quiet(o.brow[side],.11f)*alone;
        switch (what) {
        case Blink: return lid*shut*above(.045f-l.arch,0,.04f);
        case Smile: return lid*shut*above(l.arch,.005f,.045f);
        case Wide: return lid*(l.opens?1:.9f*above(high,.1f,.25f))*above(l.rise/c,.04f,.14f)*above(.5f-l.fall/c,0,.3f);
        case Narrow: return lid*fits(l.closes/c,.5f,.13f)*above(.15f-l.rise/c,0,.1f);
        case BrowAngry: return brow*above(-tilt,.01f,.07f);
        case BrowSad: return brow*above(tilt,.01f,.07f);
        case BrowUp: return brow*above((l.inner+l.outer)*.5f/size,.02f,.08f)*fits(tilt,0,.04f);
        case BrowDown: return brow*above(-(l.inner+l.outer)*.5f/size,.02f,.08f)*fits(tilt,0,.04f);
        default: return 0;
        }
    };
    struct Pick {int key=-1;float score{};};
    // What closes the eyes one way does not close them another way.
    std::array<bool,127> closing{};
    const auto both=[&](Name what) {
        // One key for both eyes, or the best one a side.
        Pick one,side[2];
        for (size_t k=0;k<127;++k) {
            if (closing[k]) continue;
            const float l=score_lid(what,0,k),r=score_lid(what,1,k),spread=lids[0][k].share+lids[1][k].share;
            const float balance=std::min(lids[0][k].share,lids[1][k].share)/std::max(std::max(lids[0][k].share,lids[1][k].share),1e-6f);
            const float pure=above(spread,.75f,.95f);
            if (const float t=std::min(l,r)*pure*above(balance,.35f,.7f);t>one.score) one={int(k),t};
            if (const float t=l*above(lids[0][k].share,.8f,.95f);t>side[0].score) side[0]={int(k),t};
            if (const float t=r*above(lids[1][k].share,.8f,.95f);t>side[1].score) side[1]={int(k),t};
        }
        struct Result {Pick one,left,right;} result{one,side[0],side[1]};
        return result;
    };
    const auto pair=[&](Name what,Name left,Name right) {
        const auto p=both(what);
        if (what==Blink) for (const auto &k:{p.one,p.left,p.right}) if (k.key>=0 && k.score>=sureEnough) closing[size_t(k.key)]=true;
        const float two=std::min(p.left.score,p.right.score);
        if (p.one.score>=two) tell(what,{{uint8_t(std::max(p.one.key,0))}},p.one.score);
        else tell(what,{{uint8_t(p.left.key),1,Guess::Left},{uint8_t(p.right.key),1,Guess::Right}},two);
        if (left==NameCount) return;
        // A wink needs a key of its own side.
        if (p.left.key>=0) tell(left,{{uint8_t(p.left.key),1,Guess::Left}},p.left.score);
        if (p.right.key>=0) tell(right,{{uint8_t(p.right.key),1,Guess::Right}},p.right.score);
    };
    pair(Blink,Wink2,Wink2Right);
    pair(Smile,Wink,WinkRight);
    for (const Name what:{Wide,Narrow,BrowAngry,BrowSad,BrowUp,BrowDown}) pair(what,NameCount,NameCount);

    // The mouth. How far it opens for the other vowels goes by how far it does for A. Every key shows one shape at
    // most, and the best distribution of all counts.
    constexpr Name vowels[]={I,U,E,O};
    const auto vowel=[&](Name what,const Lips &m,float wide) -> float {
        const float o=m.opens/wide,w=m.widens;
        const float whole=above(m.share,.7f,.9f)*above(.06f-m.lopsided,0,.04f)*fits(m.corners,0,.09f)*m.alone;
        switch (what) {
        case A: return whole*above(m.opens,.08f,.15f)*fits(w,0,.14f)*above(.7f-m.opens,0,.2f);
        case I: return whole*fits(o,.22f,.13f)*above(w,.08f,.26f)*above(.9f-w,0,.2f);
        case U: return whole*fits(o,.33f,.16f)*above(-w,.12f,.32f)*above(.9f+w,0,.2f);
        case E: return whole*fits(o,.5f,.15f)*fits(w,.22f,.13f);
        case O: return whole*fits(o,.74f,.2f)*fits(w,-.32f,.15f);
        default: return 0;
        }
    };
    for (size_t k=0;k<127;++k) for (const int side:{0,1}) lips[k].alone*=quiet(std::max(others[k].lid[side],others[k].brow[side])*closes[side]/size,.03f);
    struct Said {std::array<Pick,4> by{};float sum{};};
    Pick open;
    Said said;
    float most=0;
    for (size_t k=0;k<127;++k) {
        const float a=vowel(A,lips[k],1);
        if (a<.15f) continue;
        Said best;
        // The few best keys for each, in every combination.
        std::array<std::vector<Pick>,4> may;
        for (size_t v=0;v<4;++v) {
            for (size_t n=0;n<127;++n) if (const float t=n==k?0:vowel(vowels[v],lips[n],lips[k].opens);t>.15f) may[v].push_back({int(n),t});
            std::stable_sort(may[v].begin(),may[v].end(),[](const Pick &x,const Pick &y) {return x.score>y.score;});
            may[v].resize(std::min<size_t>(may[v].size(),4));
            may[v].push_back({});
        }
        for (const auto &i:may[0]) for (const auto &u:may[1]) for (const auto &e:may[2]) for (const auto &o:may[3]) {
            const std::array<Pick,4> by{i,u,e,o};
            bool twice=false;
            float sum=0;
            for (size_t x=0;x<4;++x) {sum+=by[x].score;for (size_t y=0;y<x;++y) twice=twice || (by[x].key>=0 && by[x].key==by[y].key);}
            if (!twice && sum>best.sum) best={by,sum};
        }
        if (best.sum+2*a>most) {most=best.sum+2*a;open={int(k),a};said=best;}
    }
    if (open.key>=0) {
        tell(A,{{uint8_t(open.key)}},open.score);
        bool other=false;
        for (const auto &p:said.by) other=other || p.score>=sureEnough;
        // A face with nothing but an open mouth says everything with it.
        constexpr float weights[]={.35f,.3f,.5f,.7f};
        for (size_t v=0;v<4;++v) {
            if (!other) tell(vowels[v],{{uint8_t(open.key),weights[v]}},open.score*.8f);
            else if (said.by[v].key>=0) tell(vowels[v],{{uint8_t(said.by[v].key)}},said.by[v].score);
        }
    }
    for (const Name what:{MouthSmile,MouthSad}) {
        Pick best;
        for (size_t k=0;k<127;++k) {
            const auto &m=lips[k];
            const float way=what==MouthSmile?1.f:-1.f,t=above(m.share,.7f,.9f)*above(.05f-m.opens,0,.03f)*above(std::min(m.corners*way,m.ends*way),.01f,.026f)*
                above(.045f-m.lopsided,0,.025f)*m.alone*(.9f+.1f*above(m.corners*way,.02f,.1f))*fits(m.widens,what==MouthSmile?.12f:-.03f,.2f);
            if (t>best.score) best={int(k),t};
        }
        if (best.key>=0) tell(what,{{uint8_t(best.key)}},best.score);
    }
    std::stable_sort(found.begin(),found.end(),[](const Guess &x,const Guess &y) {
        const auto at=[](const Guess &g) {
            size_t n=0;
            while (n<NameCount && names[n][0]!=g.expression) ++n;
            return n;
        };
        return at(x)<at(y);
    });
    return found;
}
}
