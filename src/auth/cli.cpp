#include "bruce/auth/auth.hpp"
#include <cerrno>
#include <charconv>
#include <csignal>
#include <fcntl.h>
#include <iostream>
#include <map>
#include <set>
#include <termios.h>
#include <unistd.h>
namespace {
  using namespace bruce::auth;
  volatile std::sig_atomic_t terminal_fd=-1;
  termios saved_terminal{};
  void interrupted(int signal){
    if(terminal_fd>=0)tcsetattr(terminal_fd,TCSANOW,&saved_terminal);
    _exit(128+signal);
  }
  struct Terminal {
    int fd=-1;
    bool hidden=false;
    std::array<struct sigaction,5> old{};
    static constexpr std::array<int,5> signals{
      SIGINT,SIGTERM,SIGHUP,SIGQUIT,SIGTSTP
    };
    Terminal(){
      fd=open("/dev/tty",O_RDWR|O_CLOEXEC|O_NOFOLLOW);
      if(fd<0)throw Error("no terminal; use --password-fd with a pipe");
      if(tcgetattr(fd,&saved_terminal)!=0){
        close(fd);
        fd=-1;
        throw Error("cannot read terminal settings");
      }
      sigset_t set,previous;
      sigemptyset(&set);
      for(int s:signals)sigaddset(&set,s);
      sigprocmask(SIG_BLOCK,&set,&previous);
      struct sigaction action{};
      action.sa_handler=interrupted;
      sigemptyset(&action.sa_mask);
      for(std::size_t i=0;i<signals.size();++i)sigaction(signals[i],&action,&old[i]);
      terminal_fd=fd;
      auto changed=saved_terminal;
      changed.c_lflag&=static_cast<tcflag_t>(~ECHO);
      hidden=tcsetattr(fd,TCSAFLUSH,&changed)==0;
      sigprocmask(SIG_SETMASK,&previous,nullptr);
      if(!hidden){
        restore();
        throw Error("cannot disable password echo");
      }
      const char prompt[]="Password: ";
      if(write(fd,prompt,sizeof(prompt)-1)<0){
        restore();
        throw Error("cannot prompt for password");
      }
    }
    void restore()noexcept{
      if(fd<0)return;
      sigset_t set,previous;
      sigemptyset(&set);
      for(int s:signals)sigaddset(&set,s);
      sigprocmask(SIG_BLOCK,&set,&previous);
      if(hidden)tcsetattr(fd,TCSAFLUSH,&saved_terminal);
      terminal_fd=-1;
      for(std::size_t i=0;i<signals.size();++i)sigaction(signals[i],&old[i],nullptr);
      close(fd);
      fd=-1;
      sigprocmask(SIG_SETMASK,&previous,nullptr);
    }
    ~Terminal(){
      restore();
    }
  };
  Bytes read_password(int fd,bool line){
    Bytes out;
    for(;;){
      Byte c=0;
      auto n=read(fd,&c,1);
      if(n<0){
        if(errno==EINTR)continue;
        throw Error("password read failed");
      }
      if(!n||(line&&c=='\n'))break;
      if(out.size()==1024)throw Error("password exceeds 1024 bytes");
      out.push_back(c);
      erase(&c,1);
    }
    validate_password(out);
    return out;
  }
  void usage(){
    std::cout<<"BRUCE Auth v1 (local experimental reference)\n" "bruce-auth <command> --db DIR --secret-store DIR [options]\n" "  init\n  register --user NAME --factor-file FILE [--password-fd FD]\n" "  login --user NAME --factor-file FILE [--password-fd FD]\n  status --user NAME\n" "  backup --out FILE --recovery-key-out FILE\n  restore --in FILE --recovery-key-file FILE\n" "Password FD reads exact bytes until EOF. No password argument or environment option.\n";
  }
}
int main(int argc,char**argv){
  using namespace bruce::auth;
  try{
    if(argc==2&&(std::string_view(argv[1])=="--help"||std::string_view(argv[1])=="help")){
      usage();
      return 0;
    }
    if(argc<2){
      usage();
      return 1;
    }
    std::string command=argv[1];
    std::map<std::string,std::string> opts;
    std::set<std::string> allowed{
      "--db","--secret-store"
    };
    if(command=="register"||command=="login")allowed.insert({
      "--user","--factor-file","--password-fd"
    });
    else if(command=="status")allowed.insert("--user");
    else if(command=="backup")allowed.insert({
      "--out","--recovery-key-out"
    });
    else if(command=="restore")allowed.insert({
      "--in","--recovery-key-file"
    });
    else if(command!="init")throw Error("unknown command");
    for(int i=2;i<argc;i+=2){
      std::string key=argv[i];
      if(!allowed.count(key)||i+1>=argc||!opts.emplace(key,argv[i+1]).second)throw Error("unknown, duplicate or incomplete option");
    }
    auto need=[&](const std::string& k)->std::string{
      auto it=opts.find(k);
      if(it==opts.end())throw Error("missing required option");
      return it->second;
    };
    Paths paths{
      need("--db"),need("--secret-store")
    };
    if(command=="init"){
      LocalSecretStore::initialize(paths);
      std::cout<<"initialized\n";
      return 0;
    }
    if(command=="restore"){
      LocalSecretStore::restore(paths,need("--in"),need("--recovery-key-file"));
      std::cout<<"restored\n";
      return 0;
    }
    LocalSecretStore store(paths);
    AuthService auth(store);
    if(command=="status"){
      auto status=auth.status(need("--user"));
      std::cout<<"version="<<status.version<<" pipeline="<<status.pipeline<<'\n';
      return 0;
    }
    if(command=="backup"){
      auth.backup(need("--out"),need("--recovery-key-out"));
      std::cout<<"backup written; keep the recovery key separately\n";
      return 0;
    }
    auto user=need("--user");
    validate_user(user);
    auto factor=file_digest(need("--factor-file"));
    Bytes password;
    if(opts.count("--password-fd")){
      auto text=opts.at("--password-fd");
      int fd=-1;
      auto result=std::from_chars(text.data(),text.data()+text.size(),fd);
      if(result.ec!=std::errc{}
      ||result.ptr!=text.data()+text.size()||fd<0||isatty(fd))throw Error("password FD must be a non-terminal descriptor");
      password=read_password(fd,false);
    }
    else{
      Terminal terminal;
      password=read_password(terminal.fd,true);
      const char newline='\n';
      if(write(terminal.fd,&newline,1)<0)throw Error("terminal write failed");
    }
    if(command=="register"){
      auto s=auth.register_user(user,password,factor);
      std::cout<<"registered version="<<s.version<<'\n';
      return 0;
    }
    if(auth.authenticate_and_advance(user,password,factor)==LoginResult::rejected){
      std::cerr<<"authentication rejected\n";
      return 2;
    }
    std::cout<<"authenticated and advanced\n";
    return 0;
  }
  catch(const CommitUnclear&e){
    std::cerr<<e.what()<<'\n';
    return 3;
  }
  catch(const std::exception&e){
    std::cerr<<"error: "<<e.what()<<'\n';
    return 1;
  }
}
