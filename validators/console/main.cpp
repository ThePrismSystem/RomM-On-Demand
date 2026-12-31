#include <map>
#include <optional>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <string>
#include <vector>
#include <stdexcept>
#include <sys/stat.h>
#include <cerrno>
#include <unistd.h>
#include <fcntl.h>
#include <nlohmann/json.hpp>
#include "../shared/validator.cpp"
#include <switch.h>

#include "gui.hpp"
static std::FILE* report=nullptr;
static std::string root;
static void say(const std::string& s) {
    if(report){std::fprintf(report,"%s\n",s.c_str());std::fflush(report);fsync(fileno(report));}
    if(gui::ready)gui::status(s);
}
static bool active(){
    return appletMainLoop();
}
static unsigned buttons(){
    static PadState pad; static bool init=false;
    if(!init){padConfigureInput(1,HidNpadStyleSet_NpadStandard);padInitializeDefault(&pad);init=true;}
    padUpdate(&pad);auto k=padGetButtonsDown(&pad);
    return (k&HidNpadButton_A?1:0)|(k&HidNpadButton_B?2:0)|(k&HidNpadButton_Up?4:0)|(k&HidNpadButton_Down?8:0)|(k&HidNpadButton_Left?16:0)|(k&HidNpadButton_Right?32:0);
}
static void tick(){
    svcSleepThread(16000000);
}
static std::string input(const char* label,bool secret=false,const std::string& initial={}){
    SwkbdConfig k;char buf[512]={};
    if(R_FAILED(swkbdCreate(&k,0)))throw std::runtime_error("Keyboard unavailable");
    swkbdConfigMakePresetDefault(&k);swkbdConfigSetHeaderText(&k,label);
    swkbdConfigSetGuideText(&k,label);swkbdConfigSetInitialText(&k,secret?"":initial.c_str());
    if(secret)swkbdConfigSetPasswordFlag(&k,true);
    auto rc=swkbdShow(&k,buf,sizeof(buf));swkbdClose(&k);
    if(R_FAILED(rc))throw std::runtime_error("Input cancelled");
    return buf;
}
static void connection_form(std::string& server,std::string& user,std::string& pass){
    unsigned selected=0;bool redraw=true;
    const char* labels[]={"Server URL (HTTPS)","Username","Password","Connect and validate"};
    std::string* values[]={&server,&user,&pass};
    while(active()){
        if(redraw){
            gui::form({labels[0],labels[1],labels[2],labels[3]},
                {server,user,std::string(pass.size(),'*')},selected,
                "D-pad: Move   A: Select   B: Back"
            );redraw=false;
        }
        auto k=buttons();
        if(k&2)throw std::runtime_error("Connection setup cancelled");
        if(k&4){selected=(selected+3)%4;redraw=true;}
        if(k&8){selected=(selected+1)%4;redraw=true;}
        if(k&1){
            if(selected==3){
                if(!server.empty()&&!user.empty()&&!pass.empty()){return;}
                selected=server.empty()?0:user.empty()?1:2;
            }else{
                try{*values[selected]=input(labels[selected],selected==2,*values[selected]);}
                catch(const std::exception&){/* Cancellation returns to form. */}
            }
            redraw=true;
        }
        tick();
    }
    throw std::runtime_error("Connection setup cancelled");
}

struct SelectionCancelled : std::runtime_error {
    SelectionCancelled():
        std::runtime_error("Content selection cancelled") {}
};

static std::optional<size_t> choose_dropdown(
    const std::string& title,
    const std::vector<std::string>& entries
){
    if(entries.empty())
        throw std::runtime_error("Catalog is empty");

    size_t selected=0;
    bool redraw=true;

    while(active()){
        if(redraw){
            gui::dropdown(title,entries,selected);
            redraw=false;
        }

        const auto k=buttons();

        if(k&2)return std::nullopt;
        if(k&1)return selected;

        if(k&4){
            selected=selected?selected-1:entries.size()-1;
            redraw=true;
        }

        if(k&8){
            selected=(selected+1)%entries.size();
            redraw=true;
        }

        if(k&16){
            selected=selected>=gui::dropdown_rows
                ?selected-gui::dropdown_rows:0;
            redraw=true;
        }

        if(k&32){
            selected=std::min(
                entries.size()-1,
                selected+gui::dropdown_rows
            );
            redraw=true;
        }

        tick();
    }

    return std::nullopt;
}

static nlohmann::json select_file(
    const nlohmann::json& files,
    const char* label
){
    struct Entry {
        size_t index;
        std::string name;
    };

    std::map<std::string,std::vector<Entry>> groups;

    for(size_t i=0;i<files.size();++i){
        auto path=files[i].value(
            "virtual_path",std::string()
        );

        if(path.empty())continue;

        while(!path.empty() && path.front()=='/')
            path.erase(path.begin());

        if(path.empty())continue;

        const auto& file=files[i];
        const std::string category=file.contains("category") && file["category"].is_string()
            ? file["category"].get<std::string>() : "unclassified";
        const auto group=category+" / "+file.value("platform_slug",std::string("Other"));

        const auto name=file.value("filename",path);

        groups[group].push_back({i,name});
    }

    if(groups.empty())
        throw std::runtime_error("No catalog entries");

    std::vector<std::string> group_keys;
    std::vector<std::string> group_labels;

    for(auto& item:groups){
        auto& entries=item.second;

        std::sort(entries.begin(),entries.end(),
            [](const Entry& a,const Entry& b){
                return a.name<b.name;
            });

        group_keys.push_back(item.first);

        group_labels.push_back(
            item.first+" ("+
            std::to_string(entries.size())+")"
        );
    }

    while(active()){
        const auto group_index=choose_dropdown(
            std::string(label)+" - Folder",
            group_labels
        );

        if(!group_index)
            throw SelectionCancelled();

        const auto& group=group_keys[*group_index];
        const auto& entries=groups.at(group);

        std::vector<std::string> names;
        names.reserve(entries.size());

        for(const auto& entry:entries)
            names.push_back(entry.name);

        const auto selected=choose_dropdown(
            label,names
        );

        if(!selected)continue;

        const auto& file=files[entries[*selected].index];

        say(std::string("Selected content: ")+
            file.value("virtual_path",std::string()));

        return file;
    }

    throw SelectionCancelled();
}

#if defined(ROMM_SWITCH_VALIDATOR_DIAGNOSTICS)
static void probe_storage(const std::string& state) {
    say("RUN: SD card filesystem diagnostics");

    auto show = [](const char* operation, long result,
                   long expected = 0) {
        const int error = errno;
        const bool ok = result == expected;

        std::string message = ok ? "PASS: SD " : "FAIL: SD ";
        message += operation;
        message += " result=" + std::to_string(result);

        if (!ok)
            message += " errno=" + std::to_string(error)
                    + " (" + std::strerror(error) + ")";

        say(message);
        return ok;
    };

    std::string directory;
    bool created = false;

    for (unsigned i = 0; i < 100; ++i) {
        directory = state + "/.storage-probe-" +
                    std::to_string(std::time(nullptr)) +
                    "-" + std::to_string(i);

        errno = 0;
        int rc = mkdir(directory.c_str(), 0777);

        if (rc == 0) {
            created = true;
            show("mkdir", rc);
            break;
        }

        if (errno != EEXIST) {
            show("mkdir", rc);
            return;
        }
    }

    if (!created) {
        say("FAIL: Cannot allocate storage probe directory");
        return;
    }

    const auto a = directory + "/source";
    const auto b = directory + "/destination";

    auto create_file = [&](const std::string& path) {
        int flags = O_WRONLY | O_CREAT | O_EXCL;

#ifdef O_CLOEXEC
        flags |= O_CLOEXEC;
#endif

        errno = 0;
        int fd = ::open(path.c_str(), flags, S_IRUSR | S_IWUSR);

        if (!show("open", fd < 0 ? -1 : 0))
            return false;

        errno = 0;
        show("fchmod", ::fchmod(fd, S_IRUSR | S_IWUSR));

        errno = 0;
        show("write", ::write(fd, "R", 1), 1);

        errno = 0;
        show("fsync", ::fsync(fd));

        errno = 0;
        return show("close", ::close(fd));
    };

    if (create_file(a)) {
        errno = 0;
        if (show("rename new file", ::rename(a.c_str(), b.c_str()))) {
            if (create_file(a)) {
                errno = 0;
                show("rename replacement",
                     ::rename(a.c_str(), b.c_str()));
            }
        }
    }

    // Remove only files inside our newly created probe directory.
    for (const auto* path : {&a, &b}) {
        errno = 0;
        int rc = ::unlink(path->c_str());

        if (rc != 0 && errno != ENOENT)
            show("unlink", rc);
    }

    errno = 0;
    show("probe cleanup", ::rmdir(directory.c_str()));

    say("SD card diagnostics complete");
}

#endif

int main(int argc, char** argv){
    root="sdmc:/switch/RomM-On-Demand Validator";
    if(argc>0 && argv && argv[0]){
        std::string executable=argv[0];
        auto slash=executable.find_last_of('/');
        if(slash!=std::string::npos){
            auto directory=executable.substr(0,slash);
            if(directory!="sdmc:/switch" && directory!="/switch" && directory!="sdmc:" && !directory.empty())
                root=directory.front()=='/'?"sdmc:"+directory:directory;
        }
    }
    auto net=socketInitializeDefault();
    mkdir(root.c_str(),0777);
    const auto reports=root+"/reports";
    mkdir(reports.c_str(),0777);
    auto stamp=std::time(nullptr);
    std::tm local{};
    char date[32]{};
    if(localtime_r(&stamp,&local))std::strftime(date,sizeof(date),"%Y%m%d-%H%M%S",&local);
    std::string report_path=reports+"/RomM-On-Demand-Validator-"+(date[0]?std::string(date):std::to_string(stamp))+".txt";
    for(unsigned i=1;access(report_path.c_str(),F_OK)==0;++i)
        report_path=reports+"/RomM-On-Demand-Validator-"+std::to_string(stamp)+"-"+std::to_string(i)+".txt";
    report=std::fopen(report_path.c_str(),"w");
    if(!report)say("FAIL: Cannot open report: "+std::to_string(errno));
    else say("Report: "+report_path);
    say("RomM-On-Demand Validator");
    try {
        gui::init();
        say("Switch validator 1.2.0");
        validator::Session session(say);
        const auto state = root + "/state";

        if (::mkdir(state.c_str(), 0777) != 0 && errno != EEXIST)
            throw std::runtime_error("Unable to create state directory");

        struct stat state_info {};
        if (::stat(state.c_str(), &state_info) != 0 ||
            !S_ISDIR(state_info.st_mode))
            throw std::runtime_error("Invalid state directory");

        session.initialize(state);

#if defined(ROMM_SWITCH_VALIDATOR_DIAGNOSTICS)
        probe_storage(root+"/state");
#endif

        const bool full_memory=appletGetAppletType()==AppletType_Application;
        auto cache_choice=choose_dropdown("RAM cache (MiB)",full_memory
            ?std::vector<std::string>{"64","32","128","256"}
            :std::vector<std::string>{"64","32"});
        if(!cache_choice)throw SelectionCancelled();
        const int capacities[]={64,32,128,256};
        const int cache=capacities[*cache_choice];
        const std::string settings="{\"cache\":{\"max_size_mib\":"+std::to_string(cache)+"}}";
        session.apply_settings(cache==32?R"({"cache":{"max_size_mib":64}})":R"({"cache":{"max_size_mib":32}})");
        session.apply_settings(settings);

        session.verify_persisted_settings(root+"/state", settings);

        if(net!=0)throw std::runtime_error("Network initialization failed");

        std::string server,user,pass;
        connection_form(server,user,pass);

        if(server.find("://")==std::string::npos)
            server="https://"+server;

        if(server.rfind("https://",0)!=0)
            throw std::runtime_error("HTTPS server required");

        say("Connecting to RomM server...");
        auto files=session.connect(server,user,pass,settings,true);
        std::fill(pass.begin(),pass.end(),'\0');
        while(active()) {
            try {
                auto f=select_file(files,"Select content");
                session.validate(f.at("file_id").get<uint64_t>());
                gui::status("A: Select another file   B: Finish");
                bool again=false;
                while(active()){auto k=buttons();if(k&1){again=true;break;}if(k&2)break;tick();}
                if(!again)break;
            } catch(const SelectionCancelled&) { break; }
        }
        say("Tests completed; engine destruction follows.");

    }catch(const SelectionCancelled& e){
        say(std::string("CANCELLED: ")+e.what());
    }catch(const std::exception& e){
        say(std::string("FAIL: ")+e.what());
    }

    say("Report saved if storage was writable. Press B to exit.");
    if(report){std::fflush(report);fsync(fileno(report));std::fclose(report);report=nullptr;}
    while(active()){if(buttons()&2)break;tick();}
    gui::shutdown();socketExit();
    return 0;
}
