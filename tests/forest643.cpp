// Raw input helper for snaphu643.py. Run only in its temporary working directory.
#include "../Qt_InSAR/algorithms/QualityUnwrap.h"
#include <fstream>
int main(){
    constexpr int n=192*192;
    std::vector<float> q(n),w(n);
    if(!std::ifstream("input",std::ios::binary).read(reinterpret_cast<char*>(q.data()),4*n) ||
       !std::ifstream("weights",std::ios::binary).read(reinterpret_cast<char*>(w.data()),4*n))return 1;
    auto r=unwrap::solve(q,w,192,192,100,[](int){});
    return !std::ofstream("forest",std::ios::binary).write(reinterpret_cast<char*>(q.data()),4*n);
}
