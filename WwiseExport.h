#pragma once

namespace wwise
{
using Fields=std::initializer_list<std::pair<String,var>>;
inline void put(var& v,const String& key,const var& value)
{
    v.getDynamicObject()->setProperty(Identifier(key),value);
}
inline var obj(Fields fields={})
{
    var v(new DynamicObject());
    for(auto& [key,value]:fields) put(v,key,value);
    return v;
}
inline String text(const var& v,const String& key) {return v[Identifier(key)].toString();}
inline var list(std::initializer_list<var> values) {return Array<var>(values);}
inline var first(const var& v) {return v.size()?v[0]:var();}
inline void checkCancelled()
{
    if(auto* job=ThreadPoolJob::getCurrentThreadPoolJob();job && job->shouldExit())
        throw String("Export interrupted");
}

struct Client
{
    int port=8090;
    var call(String fn,var args=obj(),var options=obj()) const
    {
        checkCancelled();
        auto body=obj({{"uri","ak.wwise.core."+fn},{"args",args},{"options",options}});
        auto url=URL("http://127.0.0.1:"+String(port)+"/waapi").withPOSTData(JSON::toString(body,true));
        int status=0;
        auto stream=url.createInputStream(URL::InputStreamOptions(URL::ParameterHandling::inPostData)
            .withExtraHeaders("Content-Type: application/json\r\n").withConnectionTimeoutMs(4000)
            .withNumRedirectsToFollow(0).withStatusCode(&status));
        if(!stream) throw String("Open Wwise and enable WAAPI HTTP on localhost:")+String(port);
        auto result=JSON::parse(stream->readEntireStreamAsString());
        if(fn=="object.get" && text(result,"uri")=="ak.wwise.query.unknown_object") return obj();
        if(status!=200 || !result.isObject() || result.hasProperty("uri"))
            throw fn+": "+text(result,"message").substring(0,320)+" (HTTP "+String(status)+")";
        return result;
    }
    var query(String waql) const
    {
        return call("object.get",obj({{"waql","$ "+waql}}),
                    obj({{"return",list({"id","name","path","filePath","type"})}}))["return"];
    }
    var read(String id,Array<var> fields={}) const
    {
        fields.addArray({"id","name","type","path","parent.id","parent.path"});
        return first(call("object.get",obj({{"from",obj({{"id",list({id})}})}}),
                          obj({{"return",fields}}))["return"]);
    }
    void set(String id,var props) const
    {
        put(props,"object",id);
        call("object.set",obj({{"objects",list({props})},{"listMode","replaceAll"}}));
    }
};

struct Take
{
    String key,name;
    File dry,wet;
};

struct Export
{
    Client api;
    String name,destination,project,report,conflicts,previewHash;
    File folder=File::getSpecialLocation(File::tempDirectory).getChildFile("Shooter-"+Uuid().toString());
    File manifest;
    Engine engine;
    std::array<std::vector<Take>,17> takes;
    std::map<String,var> live,modifiers;
    std::set<String> active;
    var links;
    bool sending=false,overwrite=false,hasWet=false;
    int created=0,changed=0,media=0;

    ~Export(){folder.deleteRecursively();}

    void render(Voice voice,int i,String key,String label,int slot)
    {
        Take t{key,label,folder.getChildFile(name+"_"+key+".wav"),{}};
        auto& s=engine.strips[i];
        auto& tail=engine.strips[3];
        bool wet=engine.irReady && s.send>0 && !tail.mute && (!anySolo() || tail.solo);
        auto writer=[](File path){
            std::unique_ptr<OutputStream> stream=path.createOutputStream();
            if(!stream) throw String("Cannot write ")+path.getFileName();
            auto options=AudioFormatWriterOptions().withSampleRate(48000).withBitsPerSample(32).withNumChannels(2);
            auto w=WavAudioFormat().createWriterFor(stream,options);
            if(!w) throw String("Cannot create Wwise WAV");
            return w;
        };
        auto dry=writer(t.dry);
        std::unique_ptr<AudioFormatWriter> reverb;
        if(wet)
        {
            hasWet=true;
            t.wet=folder.getChildFile(name+"_"+key+"_IR.wav");
            reverb=writer(t.wet);
            engine.reverb.reset();
        }
        float low[2]{},bass[2]{};
        float k=float(std::tan(MathConstants<double>::pi*s.highPass/48000.0)),hp=k/(1+k);
        float lp=s.filter>=22000?1.f:float(1-std::exp(-MathConstants<double>::twoPi*s.filter/48000.0));
        int remaining=wet?engine.reverb.getCurrentIRSize()+engine.reverb.getLatency():0;
        AudioBuffer<float> buffer(2,512);
        for(int frame=0;voice.active || remaining>0;frame+=512)
        {
            checkCancelled();
            if(frame>=48000*120) throw String("Wwise source exceeds 120 seconds: ")+label;
            buffer.clear();
            int n=0;
            while(n<512 && voice.active)
            {
                float l=0,r=0;
                voice.render(l,r);
                buffer.setSample(0,n,l*jmin(1.f,1.f-s.pan));
                buffer.setSample(1,n,r*jmin(1.f,1.f+s.pan));
                ++n;
            }
            if(n && !dry->writeFromAudioSampleBuffer(buffer,0,n)) throw String("WAV write failed");
            if(!wet) continue;
            for(int ch=0;ch<2;ch++) for(int j=0;j<512;j++)
            {
                float x=buffer.getSample(ch,j),delta=x-bass[ch];
                bass[ch]+=2*hp*delta;
                low[ch]+=lp*((1-hp)*delta-low[ch]);
                buffer.setSample(ch,j,s.drive>0?std::tanh(low[ch]*Decibels::decibelsToGain(float(s.drive))):low[ch]);
            }
            dsp::AudioBlock<float> block(buffer);
            dsp::ProcessContextReplacing<float> context(block);
            engine.reverb.process(context);
            buffer.applyGain(0,0,512,jmin(1.f,1.f-tail.pan));
            buffer.applyGain(1,0,512,jmin(1.f,1.f+tail.pan));
            int count=n+jmin(512-n,remaining);
            remaining-=count-n;
            if(!reverb->writeFromAudioSampleBuffer(buffer,0,count)) throw String("IR write failed");
        }
        takes[slot].push_back(t);
    }
    bool anySolo() const
    {
        for(auto& s:engine.strips) if(s.solo) return true;
        return false;
    }
    void prepare(ValueTree patch)
    {
        if(name.isEmpty() || name.length()>60 || !name.containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-"))
            throw String("Use 1-60 letters, digits, underscores or hyphens for the weapon name.");
        if(!folder.createDirectory()) throw String("Cannot create temporary render folder");
        engine.restore(patch);
        if(engine.irPath.isNotEmpty() && (!engine.irReady || !std::unique_ptr<AudioFormatReader>(
                engine.formats.createReaderFor(File(engine.irPath))))) throw String("Unreadable IR: ")+engine.irPath;
        engine.prepareToPlay(48000,512);
        engine.trigger(60,1);
        std::set<String> keys;
        for(int i=0;i<4;i++)
        {
            auto& s=engine.strips[i];
            if(s.mute || (anySolo() && !s.solo)) continue;
            bool solo=false;
            for(int j=i*4;j<i*4+4;j++) solo|=engine.players[j].solo>0;
            for(auto& v:engine.voices) if(v.active && !v.clip && v.layer==i)
            {
                auto synth=v;
                synth.wait=0;
                render(synth,i,"Synth"+String(i),"Synth",16);
            }
            for(int j=i*4;j<i*4+4;j++)
            {
                auto& p=engine.players[j];
                if(p.mute || (solo && !p.solo) || p.start>=p.end) continue;
                for(auto& c:engine.banks[j].clips)
                {
                    if(!c->data.getNumSamples()) throw String("Missing audio: ")+c->file.getFileName();
                    Voice v;
                    v.active=true; v.gain=1;
                    engine.configure(v,*c,j,p.speed);
                    if(v.pos>=v.end-1) continue;
                    auto key=bank(j)+c->exportId;
                    if(!keys.insert(key).second) throw String("Duplicate clip ID in ")+bank(j);
                    auto label=c->file.getFileNameWithoutExtension().replaceCharacter(' ','_')
                        .retainCharacters("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-").substring(0,36);
                    render(v,i,key,(label.isEmpty()?String("Take"):label)+"_"+key.substring(0,12),j);
                }
            }
        }
        if(keys.empty() && takes[16].empty()) throw String("No audible layers to export");
    }

    void save()
    {
        TemporaryFile tmp(manifest);
        if(!tmp.getFile().replaceWithText(JSON::toString(links)) || !tmp.overwriteTargetFileWithTemporary())
            throw String("Cannot save Wwise links: ")+manifest.getFullPathName();
    }
    var entry(String key)
    {
        if(!links.hasProperty(key)) put(links,key,obj());
        return links[Identifier(key)];
    }
    String linked(String key) {return text(entry(key),"id");}
    void remember(String key,String id)
    {
        if(id.isEmpty()) throw String("Wwise returned no ID for ")+key;
        auto record=entry(key);
        put(record,"id",id);
        save();
    }
    bool update(String key,String field,var desired,var current={})
    {
        auto record=entry(key);
        auto old=record[Identifier(field)];
        auto equal=[](const var& a,const var& b){
            if(a.isVoid() || b.isVoid()) return a.isVoid() && b.isVoid();
            if(a.isString() || b.isString()) return a.toString()==b.toString();
            if(a.isObject() || a.isArray()) return JSON::toString(a,true)==JSON::toString(b,true);
            return std::abs(double(a)-double(b))<0.0001;
        };
        if(equal(old,desired)) return false;
        if(!old.isVoid() && !current.isVoid() && !equal(current,old) && !equal(current,desired))
        {
            conflicts+=key+" / "+field+": "+current.toString()+" -> "+desired.toString()+"\n";
            if(!overwrite) return false;
        }
        put(record,field,desired);
        ++changed;
        return true;
    }
    String node(String key,String parent,String type,String label,var props=obj(),int classId=0)
    {
        String id=linked(key);
        Array<var> fields;
        for(auto& p:props.getDynamicObject()->getProperties()) fields.add(p.name.toString());
        if(type=="Sound") fields.addArray({"originalFilePath","children"});
        if(type=="RandomSequenceContainer") fields.add("@Playlist.PlaylistObject");
        if(type=="Bus") fields.add("@Effects.Effect");
        var current;
        if(id.isNotEmpty()) current=api.read(id,fields);
        if(!current.isObject())
        {
            if(id.isNotEmpty()) report+="Recreate missing "+key+"\n";
            ++created;
            put(links,key,obj());
            if(!sending) id="#"+key;
            else
            {
                auto child=obj({{"name",label},{"type",type}});
                if(classId) put(child,"classId",classId);
                auto args=obj({{"onNameConflict","fail"},{"objects",list({obj({{"object",parent},{"children",list({child})}})})}});
                auto result=api.call("object.set",args);
                id=text(first(first(result["objects"])["children"]),"id");
                remember(key,id);
                current=api.read(id,fields);
            }
        }
        if(current.isObject() && text(current,"type")!=type) throw String("Unexpected Wwise type for ")+key;
        live[key]=current;
        auto changes=obj();
        for(auto& p:props.getDynamicObject()->getProperties())
        {
            auto value=current[p.name];
            if(value.isObject()) value=value["id"].toString();
            if(update(key,p.name.toString(),p.value,value)) put(changes,p.name.toString(),p.value);
        }
        if(sending && changes.getDynamicObject()->getProperties().size()) api.set(id,changes);
        return id;
    }
    void randomize(String key,String prop,double range)
    {
        auto label=prop=="Pitch"?"Voice Pitch":prop=="Volume"?"Voice Volume":"Initial Delay";
        auto path=text(live[key],"path")+"\\[Randomizer: "+label+"]";
        auto field="Rand"+prop;
        var current;
        if(entry(key).hasProperty(field) && std::abs(double(entry(key)[Identifier(field)])-range)>0.0001)
        {
            auto mod=modifiers.find(path);
            if(mod==modifiers.end()) current=0.0;
            else
            {
                auto& m=mod->second;
                current=bool(m["@Enabled"])?m["@Max"]:var(0.0);
                if(bool(m["@Enabled"]) && std::abs(double(m["@Min"])+double(m["@Max"]))>0.0001)
                    current=text(m,"@Min")+" to "+text(m,"@Max");
            }
        }
        if(update(key,field,range,current) && sending && (range>0 || !current.isVoid()))
            api.call("object.setRandomizer",obj({{"object",linked(key)},{"property",prop},
                {"enabled",range>0},{"min",-range},{"max",range}}));
    }
    void sound(String key,String parent,String label,File file,var props)
    {
        auto id=node(key,parent,"Sound",label,props);
        auto hash=SHA256(file).toHexString();
        auto path=text(live[key],"originalFilePath");
        auto previous=text(entry(key),"audio");
        if(path.isNotEmpty() && !File::isAbsolutePath(path)) throw String("Invalid media path: ")+path;
        if(previous==hash && path.isNotEmpty() && File(path).existsAsFile()) return;
        if(!update(key,"audio",hash,path.isNotEmpty() && File(path).existsAsFile()?var(SHA256(File(path)).toHexString()):var())
           && previous!=hash) return;
        ++media;
        if(!sending) return;
        auto sources=live[key]["children"];
        auto source=first(sources);
        auto record=entry(key);
        auto sourceId=text(record,"source");
        if(sources.size()>1 || (sources.size() && sourceId.isNotEmpty() && sourceId!=text(source,"id")))
            throw String("Audio source changed in Wwise. Check ")+text(live[key],"path");
        auto target=text(live[key],"parent.path")+"\\<Sound>"+text(live[key],"name")
            +"\\<AudioFileSource>"+(source.isObject()?text(source,"name"):String("Shooter"));
        auto item=obj({{"objectPath",target},{"audioFile",file.getFullPathName()},
                       {"originalsSubFolder","Shooter02\\"+name},{"importLanguage","SFX"}});
        auto response=api.call("audio.import",obj({{"importOperation","useExisting"},{"imports",list({item})}}));
        auto imported=api.read(id,{"originalFilePath","children"});
        auto actual=text(imported,"originalFilePath");
        auto newId=text(first(imported["children"]),"id");
        if(imported["children"].size()!=1 || newId.isEmpty() || (source.isObject() && newId!=text(source,"id"))
           || actual.isEmpty() || SHA256(File(actual)).toHexString()!=hash)
            throw String("Media import failed: ")+key+" "+JSON::toString(response["log"],true).substring(0,200);
        put(record,"source",newId);
        save();
    }
    void insert(String busKey,String fx)
    {
        auto effects=live[busKey]["@Effects.Effect"];
        for(int i=0;i<effects.size();i++) if(text(effects[i],"id")==fx) return;
        if(!sending || !update(busKey,"insert",fx)) return;
        auto slot=obj({{"type","EffectSlot"},{"name",""},{"@Effect",fx}});
        auto bus=obj({{"object",linked(busKey)},{"@Effects",list({slot})}});
        api.call("object.set",obj({{"objects",list({bus})},{"listMode","append"}}));
    }
    String bus(String key,String parent)
    {
        return node(key,parent,"Bus",name+"_"+key);
    }
    void ducking(String keyBus,String tailBus)
    {
        if(engine.duck<=0 && linked("Meter").isEmpty()) return;
        auto param=node("Duck","\\Game Parameters\\Default Work Unit","GameParameter",name+"_Duck",
                        obj({{"@Min",-60},{"@Max",0},{"@InitialValue",-60}}));
        auto meter=node("Meter","\\Effects\\Default Work Unit","Effect",name+"_Meter",
            obj({{"@GameParameter",param},{"@MeterMode",0},{"@AttackTime",0.0015},{"@ReleaseTime",0.14},
                 {"@Hold",0},{"@Min",-60},{"@Max",0}}),8454147);
        insert(keyBus,meter);
        auto id=linked("Curve");
        auto existing=id.isEmpty()?var():api.read(id,{"@Curve","@ControlInput"});
        if(!existing.isObject()) put(links,"Curve",obj());
        auto points=list({});
        for(int db:{-60,-48,-36,-30,-24,-18,-15,-12,0})
            points.append(obj({{"x",db},{"y",db==-60?0.f:-engine.duck*jmin(1.f,4.f*Decibels::decibelsToGain(float(db)))},{"shape","Linear"}}));
        auto curve=obj({{"type","Curve"},{"points",points}});
        auto spec=obj({{"@Curve",curve},{"@ControlInput",param},{"@PropertyName","BusVolume"}});
        auto previousPoints=existing["@Curve"]["points"];
        var depth;
        if(previousPoints.size()) depth=-double(previousPoints[previousPoints.size()-1]["y"]);
        bool dirty=update("Curve","depth",float(engine.duck),depth);
        dirty=update("Curve","input",param,text(existing["@ControlInput"],"id")) || dirty;
        if(!sending || !dirty) return;
        if(existing.isObject()) api.set(id,spec);
        else
        {
            put(spec,"type","RTPC"); put(spec,"name","");
            auto target=obj({{"object",tailBus},{"@RTPC",list({spec})}});
            auto r=api.call("object.set",obj({{"objects",list({target})},{"listMode","append"}}));
            remember("Curve",text(first(first(r["objects"])["@RTPC"]),"id"));
        }
    }
    void effects(int i,String busKey)
    {
        auto& s=engine.strips[i];
        auto key=names[i]+"_FX";
        if(s.drive<=0 && s.highPass<=0 && s.filter>=22000 && linked(key).isEmpty()) return;
        auto props=obj({{"@PreEQBand1Enable",s.highPass>0},{"@PreEQBand1FilterType",4},
            {"@PreEQBand1Frequency",jmax(20.f,float(s.highPass))},{"@PreEQBand2Enable",s.filter<22000},
            {"@PreEQBand2FilterType",3},{"@PreEQBand2Frequency",jmin(20000.f,float(s.filter))},
            {"@DistortionType",s.drive>0?1:0},{"@DistortionDrive",s.drive*5.f}});
        insert(busKey,node(key,"\\Effects\\Default Work Unit","Effect",name+"_"+key,props,8257539));
    }
    void move(String id,String parent)
    {
        if(sending) api.call("object.move",obj({{"object",id},{"parent",parent},{"onNameConflict","fail"}}));
    }
    String variation(const Take& t,String parent,int i,String wetBus)
    {
        auto key="Take"+t.key;
        active.insert(key);
        auto group=node(key,parent,"BlendContainer",t.name=="Synth"?names[i]+"_Synth":t.name);
        auto rec=entry(key);
        if(bool(rec["archived"]) && text(live[key],"parent.id")==linked("Archive"))
        {
            move(group,parent);
            put(rec,"archived",false);
            if(sending) save();
        }
        sound("Dry"+t.key,group,"Dry",t.dry,obj());
        auto wetKey="Wet"+t.key;
        if(t.wet!=File())
        {
            auto level=Decibels::gainToDecibels(float(engine.strips[i].send))+engine.strips[3].gain;
            sound(wetKey,group,"Reverb",t.wet,obj({{"@OverrideOutput",true},{"@OutputBus",wetBus},{"@Volume",level}}));
        }
        else if(linked(wetKey).isNotEmpty())
            node(wetKey,group,"Sound","Reverb",obj({{"@Volume",-200}}));
        return group;
    }
    void playlist(int j,String parent,String wetBus)
    {
        auto& p=engine.players[j];
        bool shuffle=p.random || engine.burst;
        auto key=bank(j);
        auto props=obj({{"@Volume",float(p.level)},{"@RandomOrSequence",shuffle?1:0},
            {"@NormalOrShuffle",0},{"@RandomAvoidRepeating",takes[j].size()>1},
            {"@RandomAvoidRepeatingCount",1},{"@PlayMechanismStepOrContinuous",1},
            {"@PlayMechanismResetPlaylistEachPlay",false}});
        auto id=node(key,parent,"RandomSequenceContainer","Bank_"+String(j%4+1),props);
        randomize(key,"Pitch",p.pitchVar*100.0);
        randomize(key,"Volume",p.gainVar);
        auto slots=list({});
        StringArray ids,current;
        auto old=live[key]["@Playlist.PlaylistObject"];
        for(int k=0;k<old.size();k++) current.add(text(old[k],"id"));
        for(auto& t:takes[j])
        {
            auto clip=variation(t,id,j/4,wetBus);
            ids.add(clip);
            slots.append(obj({{"name",""},{"type","PlaylistSlot"},{"@PlaylistObject",clip}}));
        }
        if(!shuffle)
        {
            if(update(key,"sequence",ids.joinIntoString("|"),current.joinIntoString("|")) && sending)
                api.set(id,obj({{"@Playlist",slots}}));
        }
        else if(entry(key).hasProperty("sequence"))
            entry(key).getDynamicObject()->removeProperty("sequence");
    }
    void retire()
    {
        StringArray stale;
        for(auto& p:links.getDynamicObject()->getProperties())
        {
            auto key=p.name.toString();
            if(key.startsWith("Take") && !active.count(key) && !bool(p.value["archived"])) stale.add(key);
        }
        if(stale.isEmpty()) return;
        auto archive=node("Archive",destination,"Folder",name+"_Inactive");
        for(auto key:stale)
        {
            auto cur=api.read(linked(key));
            if(!cur.isObject()) continue;
            report+="Archive inactive: "+text(cur,"path")+"\n";
            move(linked(key),archive);
            auto rec=entry(key);
            put(rec,"archived",true);
            if(sending) save();
        }
    }
    void sync()
    {
        auto mains=api.query("from type Bus where parent.type = \"WorkUnit\"");
        if(mains.size()!=1) throw String("Expected a single top-level audio bus");
        auto master=bus("Mix",text(first(mains),"id"));
        auto keyBus=bus("Key",master),tailBus=bus("Return",master);
        ducking("Key",tailBus);
        auto wetBus=hasWet?bus("Reverb",tailBus):String();
        auto root=node("Root",destination,"BlendContainer",name,obj({{"@Volume",float(engine.master)}}));
        report+=(live["Root"].isObject()?text(live["Root"],"path"):destination+"\\"+name)+"  /  Play_"+name+"\n";
        for(int i=0;i<4;i++)
        {
            auto& s=engine.strips[i];
            bool used=false;
            for(int j=i*4;j<i*4+4;j++) used|=!takes[j].empty();
            for(auto& t:takes[16]) used|=t.key=="Synth"+String(i);
            if(!used) continue;
            auto busKey=names[i]+"_Bus";
            auto output=bus(busKey,i==0?master:(i==3?tailBus:keyBus));
            effects(i,busKey);
            double delay=s.delay+(i?float(engine.charge):0.f);
            auto parent=node(names[i],root,"BlendContainer",names[i],obj({{"@Volume",float(s.gain)},
                {"@InitialDelay",delay/1000},{"@OverrideOutput",true},{"@OutputBus",output}}));
            randomize(names[i],"InitialDelay",engine.jitter/1000.0);
            report+=names[i]+"  "+String(delay,1)+" ms";
            for(int j=i*4;j<i*4+4;j++) if(!takes[j].empty())
            {
                report+="   "+String(j%4+1)+(engine.players[j].random || engine.burst?" RND":" SEQ")+" x"+String((int)takes[j].size());
                playlist(j,parent,wetBus);
            }
            for(auto& t:takes[16]) if(t.key=="Synth"+String(i))
            {
                report+="   Synth";
                variation(t,parent,i,wetBus);
            }
            report+="\n";
        }
        retire();
        auto event=node("Event","\\Events\\Default Work Unit","Event","Play_"+name);
        node("Play",event,"Action","",obj({{"@ActionType",1},{"@Target",root}}));
    }
    void run(bool apply,bool replace=false)
    {
        InterProcessLock lock("SKII_Shooter02_Wwise");
        if(!lock.enter(0)) throw String("Another Shooter export is running");
        struct Unlock {InterProcessLock& l; ~Unlock(){l.exit();}} unlock{lock};
        sending=apply; overwrite=replace;
        report.clear(); conflicts.clear(); active.clear(); live.clear(); modifiers.clear();
        created=changed=media=0;
        auto version=api.call("getInfo")["version"];
        if(int(version["year"])!=2025 || int(version["major"])!=1) throw String("Wwise 2025.1 required");
        auto info=first(api.query("from type Project"));
        auto guid=text(info,"id");
        if(guid.isEmpty()) throw String("Open a Wwise project first");
        auto identity=guid+"|"+text(info,"filePath");
        if(apply && identity!=project) throw String("Wwise project changed. Preview again.");
        project=identity;
        auto dir=library().getSiblingFile("Wwise").getChildFile(guid);
        if(!dir.createDirectory()) throw String("Cannot create Wwise link directory");
        manifest=dir.getChildFile(name+".json");
        auto hash=manifest.existsAsFile()?SHA256(manifest).toHexString():String();
        if(apply && hash!=previewHash) throw String("Export links changed. Preview again.");
        previewHash=hash;
        links=manifest.existsAsFile()?JSON::parse(manifest):obj();
        if(!links.isObject()) throw String("Invalid link file: ")+manifest.getFullPathName();
        if(destination.isEmpty()) destination="\\Containers\\Default Work Unit";
        if(!destination.startsWith("\\Containers\\") || destination.containsChar('"')) throw String("Choose a path under \\Containers\\");
        auto root=linked("Root");
        auto previous=root.isEmpty()?var():api.read(root);
        if(previous.isObject()) destination=text(previous,"parent.path");
        auto dest=first(api.query("\""+destination+"\""));
        if(!dest.isObject()) throw String("Unknown destination");
        if(!previous.isObject())
        {
            auto children=api.read(text(dest,"id"),{"children"})["children"];
            for(int i=0;i<children.size();i++) if(text(children[i],"name").equalsIgnoreCase(name))
                throw String("An unlinked object already uses this name. Choose another export name.");
        }
        if(root.isNotEmpty())
        {
            auto mods=api.call("object.get",obj({{"waql","$ from type Modifier"}}),
                obj({{"return",list({"path","@Min","@Max","@Enabled"})}}))["return"];
            for(int i=0;i<mods.size();i++) modifiers[text(mods[i],"path")]=mods[i];
        }
        report=text(info,"filePath")+"\n";
        sync();
        if(apply)
        {
            save();
            previewHash=SHA256(manifest).toHexString();
        }
        report+="New objects: "+String(created)+"    WAV imports: "+String(media)+"\n";
        if(hasWet) report+="IR rendered per clip. ";
        if(engine.burst) report+="Single shot; game controls RPM. ";
        report+="48 kHz. Pan and speed rendered. EQ, drive and ducking approximate.";
    }
};
}
