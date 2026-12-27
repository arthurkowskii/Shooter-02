#include "Plugin.cpp"
#include <iostream>

int main(int argc,char** argv)
{
    ScopedJuceInitialiser_GUI gui;
    try
    {
        wwise::Client api{18090};
        auto project=wwise::first(api.query("from type Project"));
        if((argc!=2 && argc!=3) || wwise::text(project,"name")!="ShooterWaapiTest"
           || !File(wwise::text(project,"filePath")).isAChildOf(File::getSpecialLocation(File::tempDirectory)))
            throw String("Use a temporary ShooterWaapiTest project on port 18090 and pass a WAV fixture");
        auto test=std::make_unique<wwise::Export>();
        test->api=api;
        test->name="Test_"+Uuid().toString().substring(0,8);
        std::cout<<test->name<<std::endl;
        if(argc==3)
        {
            auto source=File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[2]));
            auto xml=parseXML(source);
            if(!xml || !xml->hasTagName("Shooter02")) throw String("Invalid test preset");
            auto factory=std::make_unique<wwise::Export>();
            factory->name="Preset_"+test->name;
            factory->api=api;
            factory->prepare(ValueTree::fromXml(*xml));
            factory->run(false);
            std::cout<<factory->report<<std::endl;
            factory->run(true);
            auto repeat=std::make_unique<wwise::Export>();
            repeat->name=factory->name;
            repeat->api=api;
            repeat->prepare(ValueTree::fromXml(*xml));
            repeat->run(false);
            if(repeat->media || repeat->created || repeat->changed) throw String("Preset re-export mismatch");
        }
        Engine e;
        auto file=File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[1]));
        e.setIR(file.getFullPathName());
        for(int i:{0,4,12})
            for(int j=0;j<2;j++) e.banks[i].clips.push_back(e.decode(file));
        auto patch=e.snapshot();
        auto set=[&](String id,float v){patch.getChildWithProperty("id",id).setProperty("value",v,nullptr);};
        set("B4_Random",1);set("B4_PitchVar",0.35f);set("B4_GainVar",2);
        set("L1_Drive",4);set("L1_Filter",8500);set("L1_HighPass",100);
        set("L1_Send",0.4f);set("L1_Delay",18);set("Charge",10);set("Jitter",2);set("TailDuck",10);
        test->prepare(patch);
        test->run(false);
        std::cout<<test->report<<std::endl;
        test->run(true);
        auto original=test->linked("Dry"+test->takes[4][0].key);
        auto source=wwise::text(wwise::first(api.read(original,{"children"})["children"]),"id");
        auto body=test->linked("Body");
        auto layer=api.read(body,{"@InitialDelay"});
        if(std::abs(double(layer["@InitialDelay"])-0.028)>0.00001) throw String("Delay mismatch");
        auto seq=api.read(test->linked("B0_"),{"@Playlist.PlaylistObject"});
        if(seq["@Playlist.PlaylistObject"].size()!=2) throw String("Sequence mismatch");
        auto mods=api.call("object.get",wwise::obj({{"waql","$ from type Modifier"}}),
            wwise::obj({{"return",wwise::list({"path","@Min","@Max","@Enabled"})}}))["return"];
        bool pitch=false;
        for(int i=0;i<mods.size();i++)
            if(wwise::text(mods[i],"path").contains(test->name+"\\Body\\Bank_1\\[Randomizer: Voice Pitch]"))
                pitch=bool(mods[i]["@Enabled"]) && std::abs(double(mods[i]["@Max"])-35)<0.001
                    && std::abs(double(mods[i]["@Min"])+35)<0.001;
        if(!pitch) throw String("Pitch randomizer mismatch");
        test->run(false);
        if(test->media || test->created || test->changed) throw String("Not idempotent: ")+test->report+" "+String(test->changed);
        api.call("object.setName",wwise::obj({{"object",body},{"value","BodyRenamed"}}));
        api.set(body,wwise::obj({{"@Volume",-8}}));
        api.call("object.setRandomizer",wwise::obj({{"object",test->linked("B4_")},{"property","Pitch"},
            {"enabled",true},{"min",-42},{"max",42}}));
        auto next=std::make_unique<wwise::Export>();
        next->api=api;next->name=test->name;
        set("L1_Gain",-5);set("B4_Speed",1.3f);set("B4_PitchVar",0.5f);set("TailDuck",7);
        next->prepare(patch);
        std::swap(next->takes[0][0],next->takes[0][1]);
        auto dropped=next->takes[12].back();
        next->takes[12].pop_back();
        next->run(false);
        if(!next->conflicts.contains("@Volume") || !next->conflicts.contains("RandPitch"))
            throw String("Expected volume and pitch conflicts: ")+next->conflicts;
        next->run(true);
        auto result=api.read(body,{"@Volume"});
        auto children=api.read(original,{"children"})["children"];
        if(source.isEmpty() || children.size()!=1 || wwise::text(children[0],"id")!=source)
            throw String("Duplicated or replaced audio source");
        if(wwise::text(result,"name")!="BodyRenamed" || int(result["@Volume"])!=-8
           || next->linked("Dry"+next->takes[4][0].key)!=original || next->media!=4)
            throw String("Re-export mismatch: ")+next->report;
        next->run(true,true);
        if(int(api.read(body,{"@Volume"})["@Volume"])!=-5) throw String("Conflict resolution failed");
        next->takes[12].push_back(dropped);
        next->run(false);
        next->run(true);
        auto restored=api.read(next->linked("B12_"),{"@Playlist.PlaylistObject"});
        if(restored["@Playlist.PlaylistObject"].size()!=2) throw String("Reactivation failed");
        std::cout<<"Wwise integration passed"<<std::endl;
        return 0;
    }
    catch(const String& error){std::cerr<<error<<std::endl;return 1;}
}
