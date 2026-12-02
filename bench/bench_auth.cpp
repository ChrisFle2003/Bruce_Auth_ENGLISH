#include "bruce/auth/crypto.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <iostream>
#include <sys/resource.h>
using namespace bruce::auth;
int main(int argc,char**argv){
  try{
    if(argc<2||argc>3)throw Error("usage: bench_auth baseline|embedding [runs=5]");
    std::string mode=argv[1];
    if(mode!="baseline"&&mode!="embedding")throw Error("invalid benchmark mode");
    int runs=5;
    if(argc==3){
      std::string_view s=argv[2];
      auto r=std::from_chars(s.data(),s.data()+s.size(),runs);
      if(r.ec!=std::errc{}
      ||r.ptr!=s.data()+s.size()||runs<1||runs>100)throw Error("runs must be 1..100");
    }
    initialize_crypto();
    Key root{},seed{};
    Digest file{};
    Salt salt{};
    auto password=bytes("benchmark fixture");
    std::vector<double> samples;
    for(int i=0;i<runs;++i){
      auto begin=std::chrono::steady_clock::now();
      auto output=verifier(root,seed,"benchmark",password,file,1,salt,mode=="embedding");
      auto end=std::chrono::steady_clock::now();
      erase(output.data(),output.size());
      samples.push_back(std::chrono::duration<double,std::milli>(end-begin).count());
    }
    std::sort(samples.begin(),samples.end());
    rusage usage{};
    if(getrusage(RUSAGE_SELF,&usage))throw Error("cannot read memory usage");
    std::cout<<"{\"mode\":\""<<mode<<"\",\"runs\":"<<runs<<",\"median_ms\":"<<samples[samples.size()/2]<<",\"peak_rss_kib\":"<<usage.ru_maxrss<<",\"argon_memory_kib\":65536,\"argon_passes\":3,\"argon_lanes\":1}\n";
  }
  catch(const std::exception&e){
    std::cerr<<e.what()<<'\n';
    return 1;
  }
}
