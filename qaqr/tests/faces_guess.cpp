// Made-up faces with shape keys of every kind, in no order and without names. How many expressions are found, and how
// many of them wrong. Nothing here comes from a game.
#include "synthetic_face.h"
#include "../../DirectX11/Mira/stage/expressions.cpp"
#include <iostream>
#include <string>

using namespace mira;
using namespace synthetic;
#define CHECK(...) do {if (!(__VA_ARGS__)) {std::cerr<<"line "<<__LINE__<<": "<<#__VA_ARGS__<<"\n";failed=true;}} while(0)
static bool failed;

int main(int argc,char **argv) {
    const bool verbose=argc>1 && std::string(argv[1])=="verbose";
    struct Count {int there{},used{},good{},absent{},wrongly{};};
    std::map<std::string,Count> counts;
    constexpr int faces=400;
    for (unsigned seed=50000;seed<50000+faces;++seed) { // none of those the measures were made with
        const auto m=make(seed);
        const auto guesses=stage::guess_expressions(m.shape);
        for (const auto &[expression,sets]:m.right) {
            auto &c=counts[expression];
            const auto it=std::find_if(guesses.begin(),guesses.end(),[&](const auto &g) {return g.expression==expression;});
            std::set<int> keys;
            if (it!=guesses.end()) for (const auto &k:it->keys) keys.insert(k.key);
            const bool used=it!=guesses.end() && it->confidence>=stage::sureEnough,good=sets.contains(keys);
            if (sets.empty()) {++c.absent;c.wrongly+=used;}
            else {++c.there;c.used+=used;c.good+=used && good;}
            if (verbose && used!=good && (used || !sets.empty())) {
                std::cout<<seed<<" "<<expression<<(used?" wrong":" missed")<<" "<<(it==guesses.end()?0:it->confidence)<<":";
                for (const int k:keys) std::cout<<" "<<(m.named.contains(k)?m.named.at(k):"-");
                std::cout<<"\n";
            }
        }
    }
    int there=0,good=0,used=0,wrongly=0;
    for (const auto &[expression,c]:counts) {
        std::cout<<expression<<": "<<c.good<<" of "<<c.there<<" found, "<<c.used-c.good<<" wrong, and "<<c.wrongly<<" of "<<c.absent<<" taken for it where there is none\n";
        there+=c.there;good+=c.good;used+=c.used;wrongly+=c.wrongly;
    }
    std::cout<<faces<<" faces: "<<100.*good/there<<"% of the expressions found, "<<100.*(used-good+wrongly)/std::max(used+wrongly,1)<<"% of what would be used is wrong\n";
    CHECK(good>there*.9 && used-good+wrongly<(used+wrongly)*.01);
    // What is no face, or has nothing that closes or opens, says nothing.
    CHECK(stage::guess_expressions({}).empty());
    auto odd=make(3).shape;
    for (auto &v:odd.vertices) v+=100000;
    CHECK(stage::guess_expressions(odd).empty());
    odd=make(3).shape;
    for (auto &m:odd.moves) m={.5f,0,0};
    CHECK(stage::guess_expressions(odd).size()<3);
    CHECK(stage::same_expression("ｳｨﾝｸ").front()=="ウィンク" && stage::same_expression("nothing").empty() && stage::exclusive("う")==stage::Exclusive::Lips &&
          stage::exclusive("笑い")==stage::Exclusive::Lids && stage::exclusive("困る")==stage::Exclusive::None);
    if (failed) return 1;
    std::cout<<"guess checks passed\n";
}
