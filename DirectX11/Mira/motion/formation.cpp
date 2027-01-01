#include "formation.h"
#include <algorithm>
#include <cmath>

namespace mira::motion {
Formation::Formation(const Performance &show) {
    const int hips=show.skeleton.find("下半身");
    if (show.dancers.size()<2 || hips<0) return;
    const size_t count=size_t(std::ceil(show.length*rate))+1;
    Pose pose;
    std::vector<Vec3> sum(count);
    for (const auto &dancer:show.dancers) {
        std::vector<Vec3> way(count+1); // the sum of all before
        for (size_t i=0;i<count;++i) {
            dancer.solver->evaluate(double(i)/rate*frameRate,pose);
            const auto at=pose.position[size_t(hips)];
            way[i+1]=way[i]+Vec3{at.x,0,at.z};
        }
        std::vector<Vec3> place(count);
        for (size_t i=0;i<count;++i) {
            const size_t from=size_t(std::max(int(i)-reach,0)),to=std::min(i+size_t(reach)+1,count);
            place[i]=(way[to]-way[from])*(1/float(to-from));
            sum[i]=sum[i]+place[i];
        }
        places.push_back(std::move(place));
    }
    const float share=1/float(places.size());
    for (auto &place:places) for (size_t i=0;i<count;++i) place[i]=place[i]-sum[i]*share;
}
Vec3 Formation::at(size_t dancer,double seconds) const {
    if (dancer>=places.size()) return {};
    const auto &place=places[dancer];
    const double x=std::clamp(seconds*rate,0.,double(place.size()-1));
    const size_t i=std::min(size_t(x),place.size()-1),next=std::min(i+1,place.size()-1);
    return place[i]+(place[next]-place[i])*float(x-double(i));
}
}
