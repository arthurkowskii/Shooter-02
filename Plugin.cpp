#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include <juce_cryptography/juce_cryptography.h>
#include <set>
#include <array>
#include <cmath>
#include <map>
#include "Envelopes.h"
#include "SynthEngines.h"
using namespace juce;
using State = AudioProcessorValueTreeState;
constexpr int layers = 4;
const StringArray names { "Onset", "Body", "Thump", "Tail" };
const Colour accents[] { Colour(0xffffd247), Colour(0xff8276ee), Colour(0xffff6546), Colour(0xff90cf49) };
String layer(int i) { return "L" + String(i) + "_"; }
String bank(int i) { return "B" + String(i) + "_"; }
File library() { return File::getSpecialLocation(File::userApplicationDataDirectory).getChildFile("SKII/Shooter 02/Presets"); }
File samplesDir() { return library().getSiblingFile("Samples"); }
File subLibrary(int i) { return library().getSiblingFile("Subpresets").getChildFile(names[i]); }
File resolveSample(const String& path)
{
    if(path.isEmpty()) return {};
    if(path.startsWithIgnoreCase("Z:\\SKII BANKS\\"))
    {
        auto local=samplesDir().getChildFile(path.fromFirstOccurrenceOf("Z:\\SKII BANKS\\",false,true));
        if(local.existsAsFile()) return local;
    }
    return File::isAbsolutePath(path)?File(path):samplesDir().getChildFile(path);
}

#include "FxRack.h"

State::ParameterLayout layout()
{
    State::ParameterLayout p;
    auto add = [&](String id, String label, float lo, float hi, float def, float step = 0.01f)
    {
        p.add(std::make_unique<AudioParameterFloat>(ParameterID(id,1),label,NormalisableRange<float>(lo,hi,step),def));
    };
    auto flag = [&](String id, String label)
    {
        p.add(std::make_unique<AudioParameterBool>(ParameterID(id,1),label,false));
    };
    add("Master","Master dB",-60,6,-6);
    add("RPM","Rate RPM",60,1800,600,1);
    add("Jitter","Timing variation ms",0,100,0);
    add("Charge","Charge ms",0,3000,0,1);
    flag("Burst","Burst");
    for (int i=0;i<4;i++)
    {
        auto l=layer(i), n=names[i]+" ";
        flag(l+"Mute",n+"Mute");
        flag(l+"Solo",n+"Solo");
        add(l+"Gain",n+"dB",-60,6,0);
        add(l+"Pan",n+"Pan",-1,1,0);
        add(l+"Delay",n+"Offset ms",0,2000,0,0.1f);
        add(l+"Drive",n+"Drive",0,20,0);
        add(l+"Filter",n+"Low pass Hz",80,22000,22000,1);
        add(l+"Send",n+"Reverb send",0,1,0);
        if(i<3)
        {
            add(l+"Synth",n+"Synth level",0,1,i==2?0.35f:0);
            add(l+"Hz",n+"Frequency",20,3000,i==2?58:320,1);
            add(l+"Sweep",n+"Pitch sweep st",-48,48,i==2?24:0);
            add(l+"Length",n+"Decay ms",10,3000,180,1);
            add(l+"FM",n+"FM depth",0,15,0);
            add(l+"Ratio",n+"FM ratio",0.1f,12,2);
            shooter::addSynthParameters(p,n,i);
        }
        for(int j=0;j<4;j++)
        {
            auto b=bank(i*4+j), t=n+String(j+1)+" ";
            for(auto key:{"Random","Mute","Solo","Trim"}) flag(b+key,t+key);
            add(b+"Level",t+"Level dB",-60,6,0);
            add(b+"Speed",t+"Speed",0.125f,4,1,0.001f);
            add(b+"PitchVar",t+"Pitch variation st",0,12,0);
            add(b+"GainVar",t+"Level variation dB",0,18,0);
            add(b+"Attack",t+"Attack ms",0,1000,0,0.1f);
            add(b+"Release",t+"Fade ms",1,3000,6,1);
            add(b+"Bend",t+"Pitch envelope st",-36,36,0);
            add(b+"BendMs",t+"Pitch time ms",1,2000,100,1);
            add(b+"Start",t+"Start %",0,100,0,0.001f);
            add(b+"End",t+"End %",0,100,100,0.001f);
            shooter::addEnvelopeParameters(p,i*4+j,t);
            flag(b+"FixedLevel",t+"Bypass level envelope");
            flag(b+"FixedSpeed",t+"Bypass speed envelope");
            add(b+"EnvMs",t+"Envelope duration ms (0 = region)",0,5000,0,1);
            add(b+"RandStart",t+"Random start %",0,100,0);
        }
    }
    for(int i=0;i<4;i++)
    {
        NormalisableRange<float> range(0,20000,1);
        range.setSkewForCentre(500);
        p.add(std::make_unique<AudioParameterFloat>(ParameterID(layer(i)+"HighPass",1),names[i]+" High pass Hz",range,0.f));
    }
    add("TailDuck","Tail ducking dB",0,24,0,0.1f);
    FxRack::parameters(p);
    return p;
}

struct Clip
{
    String exportId=Uuid().toString();
    File file;
    AudioBuffer<float> data;
    double rate=0;
    int onset=0;
    int first=0,last=0,fadeIn=0,fadeOut=0;
    void setBounds(int a,int b,int in,int out)
    {
        int n=data.getNumSamples();
        if(n>=2)
        {
            a=jlimit(0,n-2,a);
            b=jlimit(a+2,n,b);
            in=jlimit(0,b-a-1,in);
            out=jlimit(0,b-a-1-in,out);
        }
        first=a; last=b; fadeIn=in; fadeOut=out;
    }
    std::array<float,4096> peaks{};
};
struct Bank
{
    std::vector<std::shared_ptr<Clip>> clips;
    int order[5]{},remaining=0,last=-1;
    int pick(Random& rng,bool shuffle)
    {
        int n=int(clips.size());
        if(!shuffle)
        {
            remaining=0;
            return last=(last+1)%n;
        }
        if(!remaining)
        {
            remaining=n;
            for(int k=0;k<n;k++) order[k]=k;
            for(int k=n-1;k>0;k--) std::swap(order[k],order[rng.nextInt(k+1)]);
            if(n>1 && order[n-1]==last) std::swap(order[n-1],order[rng.nextInt(n-1)]);
        }
        return last=order[--remaining];
    }
};
struct Voice
{
    bool active=false;
    int layer=0,wait=0,age=0,end=0,first=0,clipIn=0,clipOut=0;
    const Clip* clip=nullptr;
    double pos=0,step=0;
    float gain=0,attack=0,fade=0,bend=0,time=1,fm=0,ratio=1;
    shooter::EnvSnapshot levEnv,spdEnv;
    double envStart=0,envLen=1;
    int envFrames=0;
    shooter::SynthVoice synth;
    void render(float& left,float& right)
    {
        if(wait>0){ --wait; return; }
        double delta=step;
        if(bend!=0 && age<time)
            delta*=std::exp2(bend*(1-age/time)/12.0);
        if(clip)
        {
            if(pos>=end-1 || (envFrames && age>=envFrames)){active=false;return;}
            int k=int(pos);
            float frac=float(pos-k);
            float a=fade>0?gain*jmin(1.f,float((end-1-pos)/(fade*step))):gain;
            if(age<attack) a*=age/attack;
            if(clipIn) a*=jmin(1.f,float((pos-first)/clipIn));
            if(clipOut) a*=jmin(1.f,float((end-1-pos)/clipOut));
            float u=envFrames?float(age)/envFrames:jlimit(0.f,1.f,float((pos-envStart)/envLen));
            if(envFrames)a*=jmin(1.f,float(envFrames-age)/jmax(1.f,jmin(fade,envFrames*.25f)));
            a*=levEnv.eval(u);
            delta*=double(spdEnv.eval(u));
            auto read=[&](int ch){
                auto v=clip->data.getReadPointer(ch);
                if(k<=first || k+2>=end) return a*(v[k]+frac*(v[k+1]-v[k]));
                float slope=0.5f*(v[k+1]-v[k-1]);
                float next=0.5f*(v[k+2]-v[k]);
                float diff=v[k+1]-v[k];
                return a*(v[k]+frac*(slope+frac*(3*diff-2*slope-next+frac*(slope+next-2*diff))));
            };
            left+=read(0);
            right+=read(clip->data.getNumChannels()-1);
            pos+=delta;
        }
        else
        {
            synth.render(left,right,age,end,gain,fm,ratio,delta);
            if(age+1>=end) active=false;
        }
        ++age;
    }
};

struct Param
{
    std::atomic<float>* value=nullptr;
    operator float() const { return value->load(); }
};

struct Engine : AudioProcessor
{
    State state{*this,nullptr,"Shooter02",layout()};
    FxRack rack;
    AudioBuffer<float> sidechains,channels[4];
    ValueTree sculptSession;
    std::atomic<int> sessionVersion{0};
    AudioFormatManager formats;
    std::array<Bank,16> banks;
    std::array<Voice,192> voices;
    struct EnvelopeParams
    {
        Param value[shooter::envPoints]{},time[shooter::envPoints]{};
        void bind(State& state,String key)
        {
            for(int k=0;k<shooter::envPoints;k++)
            {
                value[k]={state.getRawParameterValue(key+"V"+String(k))};
                if(k>0 && k<shooter::envPoints-1)time[k]={state.getRawParameterValue(key+"T"+String(k))};
            }
        }
        shooter::EnvSnapshot capture() const
        {
            float v[shooter::envPoints],t[shooter::envPoints]{};
            for(int k=0;k<shooter::envPoints;k++)
            {
                v[k]=value[k];
                if(k>0 && k<shooter::envPoints-1)t[k]=time[k];
            }
            return shooter::makeEnvelope(v,t);
        }
    };
    struct Strip { Param mute,solo,gain,pan,delay,drive,filter,send,highPass,synth,hz,sweep,length,fm,ratio;
        Param synVoices,synDetune,synSpread,synFMDecay,synWave,synModWave,synAM,synAMRatio,synDrive,synSub;
        Param oscPitch[4],oscLevel[4];
        EnvelopeParams pitchCurve,ampCurve,fmCurve; } strips[4];
    struct Player { Param random,mute,solo,level,speed,pitchVar,gainVar,attack,release,bend,bendMs,start,end,trim,randStart;
        EnvelopeParams levEnv,spdEnv;
        Param fixedLevel,fixedSpeed,envMs; } players[16];
    Param master,rpm,jitter,charge,burst,duck;
    std::vector<float> tailGain;
    float reduction=0,duckAttack=0,duckRelease=0;
    Random random;
    double sr=48000, countdown=0;
    int held=-1, cursor=0, repeats=0;
    float velocity=1, low[4][2]{}, bass[4][2]{};
    std::atomic<int> manual{0},revision{0};
    std::atomic<bool> pressed{false};
    std::atomic<float> meter[4]{};
    String title="Init", irPath, subTitles[4];
    dsp::Convolution reverb;
    AudioBuffer<float> wet;
    bool irReady=false;
    std::shared_ptr<Clip> preview;
    Voice previewVoice;
    std::atomic<int> previewBank{-1};
    CriticalSection filesLock;
    ValueTree defaults;

    Engine() : AudioProcessor(BusesProperties().withOutput("Master",AudioChannelSet::stereo(),true)
        .withOutput("Onset",AudioChannelSet::stereo(),false).withOutput("Body",AudioChannelSet::stereo(),false)
        .withOutput("Thump",AudioChannelSet::stereo(),false).withOutput("Tail",AudioChannelSet::stereo(),false))
    {
        formats.registerBasicFormats();
        rack.bind(state);
        auto p=[&](String id){return Param{state.getRawParameterValue(id)};};
        master=p("Master"); rpm=p("RPM"); jitter=p("Jitter"); charge=p("Charge"); burst=p("Burst");
        duck=p("TailDuck");
        for(int i=0;i<4;i++)
        {
            auto l=layer(i);
            auto& s=strips[i];
            s={p(l+"Mute"),p(l+"Solo"),p(l+"Gain"),p(l+"Pan"),p(l+"Delay"),p(l+"Drive"),p(l+"Filter"),p(l+"Send"),p(l+"HighPass")};
            if(i<3)
            {
                s.synth=p(l+"Synth"); s.hz=p(l+"Hz"); s.sweep=p(l+"Sweep");
                s.pitchCurve.bind(state,l+"SynPitch_");s.ampCurve.bind(state,l+"SynAmp_");
                if(i<2)s.fmCurve.bind(state,l+"SynFM_");
                s.length=p(l+"Length"); s.fm=p(l+"FM"); s.ratio=p(l+"Ratio");
                if(i==0)
                {
                    s.synVoices=p(l+"SynVoices"); s.synDetune=p(l+"SynDetune");
                    for(int k=0;k<4;k++){s.oscPitch[k]=p(l+"OscPitch"+String(k));s.oscLevel[k]=p(l+"OscLevel"+String(k));}
                    s.synSpread=p(l+"SynSpread"); s.synFMDecay=p(l+"SynFMDecay");
                }
                if(i<2)
                {
                    s.synWave=p(l+"SynWave"); s.synModWave=p(l+"SynModWave");
                    s.synAM=p(l+"SynAM"); s.synAMRatio=p(l+"SynAMRatio");
                }
                else if(i==2)
                {
                    s.synWave=p(l+"SynWave"); s.synDrive=p(l+"SynDrive"); s.synSub=p(l+"SynSub");
                }
            }
        }
        for(int i=0;i<16;i++)
        {
            auto b=bank(i);
            players[i]={p(b+"Random"),p(b+"Mute"),p(b+"Solo"),p(b+"Level"),p(b+"Speed"),p(b+"PitchVar"),
                p(b+"GainVar"),p(b+"Attack"),p(b+"Release"),p(b+"Bend"),p(b+"BendMs"),p(b+"Start"),p(b+"End"),p(b+"Trim")};
            auto& pl=players[i];
            pl.randStart=p(b+"RandStart");
            pl.fixedLevel=p(b+"FixedLevel");pl.fixedSpeed=p(b+"FixedSpeed");pl.envMs=p(b+"EnvMs");
            pl.levEnv.bind(state,b+"EnvL_"); pl.spdEnv.bind(state,b+"EnvS_");
        }
        defaults=state.copyState();
    }
    bool isBusesLayoutSupported(const BusesLayout& b) const override
    {
        if(b.getMainOutputChannelSet()!=AudioChannelSet::stereo()) return false;
        for(auto& set:b.outputBuses) if(!set.isDisabled() && set!=AudioChannelSet::stereo()) return false;
        return true;
    }
    void reset() override
    {
        for(auto& v:voices) v.active=false;
        for(auto& b:banks){ b.remaining=0; b.last=-1; }
        for(auto& row:low) row[0]=row[1]=0;
        for(auto& row:bass) row[0]=row[1]=0;
        reduction=0;
        held=-1; countdown=0;
        rack.reset();
        reverb.reset();
    }
    void prepareToPlay(double rate,int block) override
    {
        sr=rate;
        wet.setSize(2,jmax(512,block));
        sidechains.setSize(4,wet.getNumSamples());
        for(auto& c:channels)c.setSize(2,wet.getNumSamples());
        rack.prepare(sr,wet.getNumSamples());
        tailGain.resize(wet.getNumSamples());
        duckAttack=float(1-std::exp(-1/(0.0015*sr)));
        duckRelease=float(1-std::exp(-1/(0.140*sr)));
        reverb.prepare({sr,(uint32)wet.getNumSamples(),2});
        reset();
    }
    void releaseResources() override {}
    std::shared_ptr<Clip> decode(const File& file)
    {
        auto c=std::make_shared<Clip>();
        c->file=file;
        std::unique_ptr<AudioFormatReader> r(formats.createReaderFor(file));
        if(!r || r->sampleRate<=0 || r->lengthInSamples<2 || r->lengthInSamples>24000000) return c;
        c->rate=r->sampleRate;
        int n=(int)r->lengthInSamples;
        c->data.setSize(2,n);
        c->last=n;
        if(!r->read(&c->data,0,n,0,true,true)){ c->data.setSize(0,0); c->rate=0; return c; }
        for(int k=0;k<4096;k++)
        {
            int a=int(double(k)*n/4096),b=int(double(k+1)*n/4096);
            c->peaks[k]=c->data.getMagnitude(a,b-a);
        }
        float threshold=*std::max_element(c->peaks.begin(),c->peaks.end())*0.08f;
        while(c->onset<n-1 && std::abs(c->data.getSample(0,c->onset))<threshold
            && std::abs(c->data.getSample(1,c->onset))<threshold) ++c->onset;
        c->onset=jmax(0,c->onset-int(c->rate*0.001));
        return c;
    }
    void configure(Voice& v,const Clip& c,int index,double speed,float randomUnit=0.f) const
    {
        auto& p=players[index];
        int len=c.last-c.first;
        v.clip=&c;
        double start=(p.trim?jmax(c.first,c.onset):c.first)+len*0.01*p.start;
        int endInt=c.first+int(len*0.01*p.end);
        double end=double(endInt);
        if(p.randStart>0 && randomUnit>0)
        {
            double room=end-start-jmax(2.0,c.rate*0.001*float(p.envMs)*speed);
            if(room>0)
                start+=room*0.01*double(p.randStart)*double(jlimit(0.f,1.f,randomUnit));
        }
        v.pos=start;
        v.first=int(v.pos);
        v.end=endInt;
        v.step=c.rate/sr*speed;
        v.attack=float(sr*0.001*p.attack); v.fade=float(sr*0.001*p.release);
        v.clipIn=c.fadeIn; v.clipOut=c.fadeOut;
        v.bend=p.bend; v.time=float(sr*0.001*p.bendMs);
        v.levEnv=p.fixedLevel?shooter::EnvSnapshot{}:p.levEnv.capture();
        v.spdEnv=p.fixedSpeed?shooter::EnvSnapshot{}:p.spdEnv.capture();
        v.envFrames=roundToInt(sr*.001*float(p.envMs));
        v.envStart=start;
        v.envLen=jmax(1.0,end-start);
    }
    void audition(std::shared_ptr<Clip> c,int index=-1)
    {
        const ScopedLock l(getCallbackLock());
        preview.swap(c);
        previewVoice={};
        previewBank=-1;
        if(!preview || preview->rate<=0) return;
        previewBank=index;
        previewVoice.active=true;
        previewVoice.gain=0.5f;
        if(index>=0) configure(previewVoice,*preview,index,players[index].speed);
        else
        {
            previewVoice.clip=preview.get();
            previewVoice.step=preview->rate/sr;
            previewVoice.end=preview->data.getNumSamples();
        }
    }
    void replace(int i,Bank b)
    {
        const ScopedLock lock(filesLock);
        const ScopedLock audio(getCallbackLock());
        for(auto& v:voices) if(v.layer==i/4 && v.clip) v.active=false;
        std::swap(banks[i],b);
        ++revision;
    }
    void setIR(String path)
    {
        const ScopedLock lock(filesLock);
        File f(path);
        const ScopedLock audio(getCallbackLock());
        irPath=path;
        irReady=f.existsAsFile();
        if(irReady) reverb.loadImpulseResponse(f,dsp::Convolution::Stereo::yes,dsp::Convolution::Trim::yes,0);
        ++revision;
    }
    ValueTree snapshot()
    {
        const ScopedLock lock(filesLock);
        auto tree=state.copyState();
        if(sculptSession.isValid()) tree.appendChild(sculptSession.createCopy(),nullptr);
        tree.setProperty("title",title,nullptr);
        for(int i=0;i<4;i++) tree.setProperty(layer(i)+"Title",subTitles[i],nullptr);
        auto ir=resolveSample(irPath);
        tree.setProperty("ir",ir.isAChildOf(samplesDir())?ir.getRelativePathFrom(samplesDir()):irPath,nullptr);
        for(int i=0;i<16;i++)
        {
            StringArray paths,edits,ids;
            for(auto& c:banks[i].clips)
            {
                paths.add(c->file.isAChildOf(samplesDir()) ? c->file.getRelativePathFrom(samplesDir()) : c->file.getFullPathName());
                edits.add(String(c->first)+","+String(c->last)+","+String(c->fadeIn)+","+String(c->fadeOut));
                ids.add(c->exportId);
            }
            tree.setProperty(bank(i),paths.joinIntoString("|"),nullptr);
            tree.setProperty(bank(i)+"Clips",edits.joinIntoString("|"),nullptr);
            tree.setProperty(bank(i)+"Ids",ids.joinIntoString("|"),nullptr);
        }
        return tree;
    }
    static bool belongsTo(int i,const String& id)
    {
        if(id.startsWith(layer(i))) return id!=layer(i)+"Mute" && id!=layer(i)+"Solo";
        if(i==3 && id=="TailDuck") return true;
        for(int j=i*4;j<i*4+4;j++) if(id.startsWith(bank(j))) return true;
        return false;
    }
    static ValueTree subPreset(const ValueTree& source,int i)
    {
        ValueTree t("ShooterLayer");
        t.setProperty("engine",names[i],nullptr);
        if(i==3) t.setProperty("ir",source["ir"],nullptr);
        for(int j=i*4;j<i*4+4;j++)
        {
            t.setProperty(bank(j),source[bank(j)],nullptr);
            t.setProperty(bank(j)+"Clips",source[bank(j)+"Clips"],nullptr);
            t.setProperty(bank(j)+"Ids",source[bank(j)+"Ids"],nullptr);
        }
        for(auto row:source)
            if(belongsTo(i,row["id"].toString())) t.appendChild(row.createCopy(),nullptr);
        return t;
    }
    Bank readBank(const ValueTree& t,int i)
    {
        Bank result;
        auto edits=StringArray::fromTokens(t[bank(i)+"Clips"].toString(),"|","");
        auto ids=StringArray::fromTokens(t[bank(i)+"Ids"].toString(),"|","");
        std::map<String,int> occurrences;
        for(auto path:StringArray::fromTokens(t[bank(i)].toString(),"|",""))
            if(path.isNotEmpty() && result.clips.size()<5)
            {
                auto clip=decode(resolveSample(path));
                auto id=ids[(int)result.clips.size()];
                auto fallback=path+"|"+String(++occurrences[path]);
                clip->exportId=id.length()==32 && id.containsOnly("0123456789abcdef") ? id
                    : SHA256(fallback.toUTF8()).toHexString().substring(0,32);
                auto fields=StringArray::fromTokens(edits[(int)result.clips.size()],",","");
                if(fields.size()==4 && fields[1].getIntValue()>0)
                    clip->setBounds(fields[0].getIntValue(),fields[1].getIntValue(),fields[2].getIntValue(),fields[3].getIntValue());
                result.clips.push_back(std::move(clip));
            }
        return result;
    }
    bool loadSub(int i,const ValueTree& t,const String& name)
    {
        if(!isPositiveAndBelow(i,layers) || !t.hasType("ShooterLayer") || t["engine"].toString()!=names[i]) return false;
        if(!t.getChildWithProperty("id",layer(i)+"Gain").hasProperty("value")) return false;
        std::array<Bank,4> incoming;
        for(int n=0;n<4;n++)
        {
            auto k=bank(4*i+n);
            if(!t.hasProperty(k) || !t.hasProperty(k+"Clips") || t[k].toString().retainCharacters("|").length()>=5) return false;
            incoming[n]=readBank(t,4*i+n);
            for(auto& c:incoming[n].clips) if(!c->data.getNumSamples()) return false;
        }
        auto ir=resolveSample(t["ir"].toString());
        if(i==3 && ir!=File() && !ir.existsAsFile()) return false;
        std::map<String,var> values;
        for(auto row:t)if(row.hasProperty("value"))values[row["id"].toString()]=row["value"];
        const ScopedLock lock(filesLock);
        const ScopedLock audio(getCallbackLock());
        for(auto& v:voices) if(v.layer==i) v.active=false;
        if(previewBank>=4*i && previewBank<4*i+4) audition({});
        for(int n=0;n<4;n++) std::swap(banks[4*i+n],incoming[n]);
        low[i][0]=low[i][1]=bass[i][0]=bass[i][1]=0;
        for(auto row:defaults)
        {
            auto id=row["id"].toString();
            if(!belongsTo(i,id)) continue;
            auto found=values.find(id);
            auto value=found==values.end()?row["value"]:found->second;
            auto param=state.getParameter(id);
            param->setValueNotifyingHost(param->convertTo0to1(float(value)));
        }
        subTitles[i]=name;
        if(i==3)
        {
            reduction=0;
            reverb.reset();
            setIR(ir.getFullPathName());
        }
        else ++revision;
        return true;
    }
    void restore(ValueTree t)
    {
        if(!t.hasType("Shooter02")) return;
        auto tree=defaults.createCopy();
        std::map<String,ValueTree> params;
        for(auto row:tree)params.emplace(row["id"].toString(),row);
        for(auto row:t)
        {
            auto dest=params.find(row["id"].toString());
            if(dest!=params.end() && row.hasProperty("value")) dest->second.setProperty("value",row["value"],nullptr);
        }
        std::array<Bank,16> incoming;
        for(int i=0;i<16;i++) incoming[i]=readBank(t,i);
        const ScopedLock lock(filesLock);
        const ScopedLock audio(getCallbackLock());
        reset();
        previewVoice={};
        previewBank=-1;
        banks.swap(incoming);
        state.replaceState(tree);
        sculptSession=t.getChildWithName("Sculpt").createCopy();
        ++sessionVersion;
        title=t.getProperty("title","Init").toString();
        for(int i=0;i<4;i++) subTitles[i]=t[layer(i)+"Title"].toString();
        setIR(resolveSample(t["ir"].toString()).getFullPathName());
    }
    void getStateInformation(MemoryBlock& out) override { copyXmlToBinary(*snapshot().createXml(),out); }
    void setStateInformation(const void* ptr,int size) override
    {
        if(auto xml=getXmlFromBinary(ptr,size)) restore(ValueTree::fromXml(*xml));
    }
    Voice& allocate(int i,int wait,float gain)
    {
        for(size_t n=0;n<voices.size() && voices[cursor].active;n++) cursor=(cursor+1)%voices.size();
        auto& v=voices[cursor];
        cursor=(cursor+1)%voices.size();
        v={}; v.active=true; v.layer=i; v.wait=wait; v.gain=gain;
        return v;
    }
    double interval()
    {
        double ms=60000.0/rpm;
        return sr*0.001*(ms+(random.nextFloat()*2-1)*jmin(ms*0.15,double(jitter)));
    }
    void trigger(int note,float vel)
    {
        auto vary=[&](){return random.nextFloat()*2-1;};
        bool automatic=held>=0;
        float drift=repeats/8.f;
        float pitch=repeats?std::exp2((0.16f*vary()-0.3f*drift)/12.f):1.f;
        if(repeats) vel*=Decibels::decibelsToGain(-0.8f+0.55f*vary());
        for(int i=0;i<4;i++)
        {
            if(note!=60 && note!=61+i) continue;
            auto& s=strips[i];
            int wait=int(sr*0.001*jmax(0.f,s.delay+(i && note==60?float(charge):0.f)+vary()*jitter));
            bool solo=false;
            for(int j=i*4;j<i*4+4;j++) solo|=players[j].solo>0;
            if(!solo && i<3 && s.synth>0)
            {
                auto& v=allocate(i,wait,vel*s.synth);
                v.step=MathConstants<double>::twoPi*s.hz*pitch/sr;
                v.end=int(sr*0.001*s.length*(1.f-0.08f*drift));
                v.bend=s.sweep; v.time=v.end*0.55f; v.fm=s.fm; v.ratio=s.ratio;
                v.synth.pitchCurve=s.pitchCurve.capture();v.synth.ampCurve=s.ampCurve.capture();
                if(i<2)v.synth.fmCurve=s.fmCurve.capture();
                if(i==0)
                {
                    v.synth.setupOnset(int(s.synVoices+0.5f),s.synDetune,s.synSpread,s.synFMDecay);
                    v.synth.wave=roundToInt(float(s.synWave));v.synth.modWave=roundToInt(float(s.synModWave));
                    v.synth.am=s.synAM;v.synth.amRatio=s.synAMRatio;
                    for(int k=0;k<v.synth.voices;k++)
                    {
                        v.synth.detune[k]*=std::exp2(s.oscPitch[k]/12.f);
                        v.synth.panL[k]*=s.oscLevel[k];v.synth.panR[k]*=s.oscLevel[k];
                    }
                }
                else if(i==1) v.synth.setupBody(int(s.synWave+0.5f),int(s.synModWave+0.5f),s.synAM,s.synAMRatio);
                else v.synth.setupThump(int(s.synWave+0.5f),s.synDrive,s.synSub);
            }
            for(int j=i*4;j<i*4+4;j++)
            {
                auto& b=banks[j]; auto& p=players[j];
                int n=(int)b.clips.size();
                if(!n || p.mute || (solo && !p.solo)) continue;
                int index=b.pick(random,automatic || p.random);
                auto c=b.clips[index].get();
                int len=c->data.getNumSamples();
                if(!len || p.start>=p.end) continue;
                auto& v=allocate(i,wait,vel*Decibels::decibelsToGain(p.level+vary()*p.gainVar));
                float randomStart=p.randStart>0?random.nextFloat():0.f;
                configure(v,*c,j,p.speed*pitch*std::exp2(vary()*p.pitchVar/12.0),randomStart);
                if(repeats)
                {
                    v.gain*=Decibels::decibelsToGain(0.85f*vary()+(i==3?1.2f*drift:0.f));
                    if(!c->fadeIn && v.attack>0 && v.end>v.pos+1)
                        v.pos+=random.nextFloat()*jmin(c->rate*0.0006,(v.end-v.pos-1)*0.05);
                    v.attack*=1.f+0.12f*vary();
                    v.fade*=1.f+0.15f*vary();
                }
            }
        }
    }
    void event(int note,float vel)
    {
        if(note<60 || note>64) return;
        if(vel<=0){ if(note==held) held=-1; return; }
        held=burst?note:-1; velocity=vel; repeats=0;
        trigger(note,vel);
        if(held>=0) countdown=interval();
    }
    void processBlock(AudioBuffer<float>& out,MidiBuffer& midi) override
    {
        ScopedNoDenormals clean;
        out.clear();
        int hit=manual.exchange(0);
        if(hit&1) event(60,1.f);
        if((hit&2) && !pressed) event(60,0);
        float gain[4][2],drive[4],cut[4],hp[4],peak[4]{};
        int bus[4];
        bool solo=false;
        for(auto& s:strips) solo|=s.solo>0;
        for(int i=0;i<4;i++)
        {
            auto& s=strips[i];
            float g=s.mute || (solo&&!s.solo)?0.f:Decibels::decibelsToGain(float(s.gain));
            gain[i][0]=g*jmin(1.f,1.f-s.pan); gain[i][1]=g*jmin(1.f,1.f+s.pan);
            cut[i]=s.filter>=22000?1.f:float(1-std::exp(-6.2831853*s.filter/sr));
            double k=std::tan(MathConstants<double>::pi*jmin(0.49,double(s.highPass)/sr));
            hp[i]=float(k/(1+k));
            drive[i]=s.drive>0?Decibels::decibelsToGain(float(s.drive)):0;
            bus[i]=getChannelCountOfBus(false,i+1)==2?getChannelIndexInProcessBlockBuffer(false,i+1,0):-1;
        }
        auto it=midi.begin();
        float output=Decibels::decibelsToGain(float(master));
        float depth=duck;
        auto dst=out.getArrayOfWritePointers();
        for(int base=0;base<out.getNumSamples();)
        {
            int count=jmin(wet.getNumSamples(),out.getNumSamples()-base);
            wet.clear();
            for(int k=0;k<count;k++)
            {
                int t=base+k;
                while(it!=midi.end() && (*it).samplePosition<=t)
                {
                    auto m=*it; ++it;
                    if(m.numBytes<3) continue;
                    int type=m.data[0]&240;
                    if(type==144 || type==128) event(m.data[1],type==144?m.data[2]/127.f:0);
                    if(type==176 && (m.data[1]==123 || m.data[1]==120)) reset();
                }
                if(!burst) held=-1;
                if(held>=0 && countdown<=0)
                {
                    repeats=jmin(8,repeats+1);
                    trigger(held,velocity);
                    countdown+=interval();
                }
                --countdown;
                float mix[4][2]{};
                for(auto& v:voices) if(v.active) v.render(mix[v.layer][0],mix[v.layer][1]);
                for(int i=0;i<4;i++)
                {
                    sidechains.setSample(i,k,jmax(std::abs(mix[i][0]),std::abs(mix[i][1])));
                    for(int ch=0;ch<2;ch++)
                    {
                        auto& z=bass[i][ch];
                        float input=mix[i][ch];
                        if(hp[i]>0)
                        {
                            float delta=input-z;
                            z+=2*hp[i]*delta;
                            input=(1-hp[i])*delta;
                        }
                        else z=0;
                        auto& y=low[i][ch];
                        y+=cut[i]*(input-y);
                        channels[i].setSample(ch,k,drive[i]?std::tanh(y*drive[i]):y);
                    }
                }
            }
            for(int i=0;i<3;i++)rack.process(i,channels[i],count,sidechains);
            for(int k=0;k<count;k++)
            {
                int t=base+k;
                float key=0;
                for(int i=0;i<4;i++)
                {
                    for(int ch=0;ch<2;ch++)
                    {
                        float x=channels[i].getSample(ch,k)*gain[i][ch];
                        if(i==1 || i==2) key=jmax(key,std::abs(x));
                        if(irReady) wet.addSample(ch,k,x*strips[i].send);
                        if(i==3)
                        {
                            if(ch==0)
                            {
                                float target=depth*jmin(1.f,4.f*key);
                                reduction+=(target-reduction)*(target>reduction?duckAttack:duckRelease);
                                tailGain[k]=Decibels::decibelsToGain(-reduction);
                            }
                            continue;
                        }
                        peak[i]=jmax(peak[i],std::abs(x));
                        if(bus[i]>=0) dst[bus[i]+ch][t]=x;
                        dst[ch][t]+=x;
                    }
                }
            }
            if(irReady)
            {
                auto block=dsp::AudioBlock<float>(wet).getSubBlock(0,count);
                dsp::ProcessContextReplacing<float> context(block);
                reverb.process(context);
                for(int ch=0;ch<2;ch++)channels[3].addFrom(ch,0,wet,ch,0,count);
            }
            rack.process(3,channels[3],count,sidechains);
            for(int k=0;k<count;k++)
            {
                for(int ch=0;ch<2;ch++)
                {
                    float x=channels[3].getSample(ch,k)*gain[3][ch]*tailGain[k];
                    peak[3]=jmax(peak[3],std::abs(x));
                    dst[ch][base+k]+=x;
                    if(bus[3]>=0) dst[bus[3]+ch][base+k]=x;
                }
            }
            AudioBuffer<float> sum(dst,2,base,count);
            rack.process(4,sum,count,sidechains);
            base+=count;
        }
        for(int i=0;i<4;i++) meter[i]=jmax(peak[i],meter[i].load());
        for(int t=0;t<out.getNumSamples() && previewVoice.active;t++)
            previewVoice.render(dst[0][t],dst[1][t]);
        if(!previewVoice.active && previewBank.load()>=0) previewBank=-1;
        for(int ch=0;ch<2;ch++) out.applyGain(ch,0,out.getNumSamples(),output);
        midi.clear();
    }
    const String getName() const override {return "Shooter 02";}
    bool acceptsMidi() const override {return true;}
    bool producesMidi() const override {return false;}
    bool isMidiEffect() const override {return false;}
    double getTailLengthSeconds() const override {return 12;}
    int getNumPrograms() override {return 1;}
    int getCurrentProgram() override {return 0;}
    void setCurrentProgram(int) override {}
    const String getProgramName(int) override {return "Current";}
    void changeProgramName(int,const String&) override {}
    bool hasEditor() const override {return true;}
    AudioProcessorEditor* createEditor() override;
};
AudioProcessor* JUCE_CALLTYPE createPluginFilter(){return new Engine;}

struct Preview : FilePreviewComponent
{
    Engine& engine;
    TextButton play{"PREVIEW"},stop{"STOP"};
    File file;
    Preview(Engine& owner):engine(owner)
    {
        setSize(140,310);
        addAndMakeVisible(play); addAndMakeVisible(stop);
        play.setBounds(12,80,116,32); stop.setBounds(12,118,116,32);
        play.onClick=[this]{ if(file.existsAsFile()) engine.audition(engine.decode(file)); };
        stop.onClick=[this]{engine.audition({});};
    }
    void selectedFileChanged(const File& f) override { file=f; engine.audition({}); }
};

String renderPatch(ValueTree patch,File folder,bool stems,int takes,double rate)
{
    auto offline=std::make_unique<Engine>();
    auto& engine=*offline;
    engine.restore(patch);
    for(auto& b:engine.banks)
        for(auto& c:b.clips)
            if(!c->data.getNumSamples()) return "Export stopped: missing audio";
    if(stems) for(int i=1;i<=4;i++) engine.getBus(false,i)->enable(true);
    int channels=stems?10:2;
    if(engine.getTotalNumOutputChannels()!=channels) return "Cannot enable outputs";
    engine.prepareToPlay(rate,512);
    auto options=AudioFormatWriterOptions().withSampleRate(rate).withBitsPerSample(32).withNumChannels(2);
    for(int n=0;n<takes;n++)
    {
        std::vector<std::unique_ptr<AudioFormatWriter>> writers;
        auto base=File::createLegalFileName(engine.title)+" "+String(n+1).paddedLeft('0',2);
        for(int i=0;i<channels/2;i++)
        {
            auto path=folder.getNonexistentChildFile(base+" "+(i?names[i-1]:String("Mix")),".wav");
            std::unique_ptr<OutputStream> stream=path.createOutputStream();
            if(!stream) return "Cannot write "+path.getFileName();
            auto writer=WavAudioFormat().createWriterFor(stream,options);
            if(!writer) return "Cannot create WAV";
            writers.push_back(std::move(writer));
        }
        AudioBuffer<float> buffer(channels,512);
        MidiBuffer midi;
        midi.addEvent(MidiMessage::noteOn(1,60,1.f),0);
        double last=0;
        int release=int(rate*0.5);
        for(int t=0;t<rate*120;t+=512)
        {
            if(t<=release && t+512>release) midi.addEvent(MidiMessage::noteOff(1,60),release-t);
            engine.processBlock(buffer,midi);
            for(int i=0;i<channels/2;i++)
                if(!writers[i]->writeFromFloatArrays(buffer.getArrayOfReadPointers()+i*2,2,512)) return "WAV write failed";
            if(buffer.getMagnitude(0,512)>0.00001f) last=t;
            if(t>release && t-last>rate*0.5 &&
               std::none_of(engine.voices.begin(),engine.voices.end(),[](auto& v){return v.active;})) break;
            if(t+512>=rate*120) return "Export stopped at 120 seconds";
        }
        engine.reset();
    }
    return "Exported "+String(takes)+" take(s) to "+folder.getFileName();
}

#include "WwiseExport.h"

struct ConsoleSkin : LookAndFeel_V4
{
    const Colour edge{0xff181b22},light{0xffedf0f6},muted{0xffbac1ce};
    ConsoleSkin()
    {
        setColour(TextButton::buttonColourId,Colour(0xff444955));
        setColour(TextButton::buttonOnColourId,Colour(0xffbd492f));
        setColour(ComboBox::backgroundColourId,Colour(0xff22252c));
        setColour(ComboBox::outlineColourId,edge);
        setColour(Label::textColourId,light);
        setColour(TextEditor::backgroundColourId,Colour(0xff252933));
        setColour(TextEditor::outlineColourId,edge);
        setColour(ScrollBar::thumbColourId,Colour(0xff808592));
    }
    Font getTextButtonFont(TextButton&,int h) override {return FontOptions(h>40?16.f:12.5f,Font::bold);}
    Font getComboBoxFont(ComboBox&) override {return FontOptions(15.f,Font::bold);}
    void positionComboBoxText(ComboBox& b,Label& l) override
    {
        l.setBounds(0,0,b.getWidth()-18,b.getHeight()); l.setFont(getComboBoxFont(b)); l.setJustificationType(Justification::centred);
    }
    void drawButtonBackground(Graphics& g,Button& b,const Colour& base,bool hover,bool down) override
    {
        auto r=b.getLocalBounds().toFloat().reduced(0.5f);
        bool fire=b.getButtonText()=="FIRE";
        if(b.getComponentID()=="tab")
        {
            Path tab;
            tab.startNewSubPath(0,r.getBottom());tab.lineTo(9,1);tab.lineTo(r.getRight()-9,1);
            tab.lineTo(r.getRight(),r.getBottom());tab.closeSubPath();
            g.setColour(hover?base.brighter(0.15f):base);g.fillPath(tab);
            return;
        }
        if(!fire && b.getHeight()<=26)
        {
            g.setColour(down?base.darker():hover?base.brighter(0.2f):base);
            g.fillRoundedRectangle(r,2);
            if(b.getComponentID()=="preview")
            {
                g.setColour(Colours::white.withAlpha(b.isEnabled()?1.f:0.25f));
                if(b.getToggleState()) g.fillRect(8,6,11,11);
                else
                {
                    Path triangle;
                    triangle.addTriangle(9,5,9,18,20,11.5f);
                    g.fillPath(triangle);
                }
            }
            return;
        }
        float radius=fire?14.f:2.f;
        if(fire)
        {
            g.setColour(edge);g.fillRoundedRectangle(r,radius+2);
            r.reduce(4,4);
        }
        auto c=down?base.darker(0.3f):hover?base.brighter(0.18f):base;
        g.setGradientFill(ColourGradient(c.brighter(fire?0.35f:0.09f),0,r.getY(),c.darker(fire?0.38f:0.13f),0,r.getBottom(),false));
        g.fillRoundedRectangle(r,radius);
        g.setColour(edge);g.drawRoundedRectangle(r,radius,1);
        g.setColour(Colours::white.withAlpha(fire?0.32f:0.09f));g.drawRoundedRectangle(r.reduced(1),radius,1);
    }
    void drawRotarySlider(Graphics& g,int x,int y,int w,int h,float v,float,float,Slider& s) override
    {
        float cx=x+w*0.5f,cy=y+h*0.5f,r=jmin(w,h)*0.45f;
        float start=-2.38f,angle=start+4.76f*v;
        auto colour=s.findColour(Slider::rotarySliderFillColourId);
        auto arc=[&](float end,Colour c){
            Path p;p.addCentredArc(cx,cy,r,r,0,start,end,true);
            g.setColour(c);g.strokePath(p,PathStrokeType(jmax(3.f,r*0.24f)));
        };
        arc(2.38f,edge);arc(angle,colour);
        g.setColour(light);g.fillEllipse(cx+r*std::sin(angle)-2.4f,cy-r*std::cos(angle)-2.4f,4.8f,4.8f);
        if(r>=21)
        {
            g.setFont(FontOptions(r>28?14.f:12.f,Font::bold));
            g.drawText(s.getTextFromValue(s.getValue()),x,y,w,h,Justification::centred);
        }
    }
    void drawLinearSlider(Graphics& g,int,int,int w,int h,float pos,float,float,Slider::SliderStyle,Slider& s) override
    {
        if(s.isHorizontal())
        {
            w=s.getWidth();
            g.setColour(edge);g.fillRoundedRectangle(0,0,float(w),float(h),3);
            float ratio=float(s.valueToProportionOfLength(s.getValue()));
            g.setColour(s.findColour(Slider::trackColourId).withAlpha(0.35f));g.fillRect(1,1,int((w-2)*ratio),h-2);
            g.setColour(light);g.setFont(FontOptions(11.5f,Font::bold));
            g.drawText(s.getName(),6,0,w/2,h,Justification::centredLeft);
            g.drawText(s.getTextFromValue(s.getValue()),w/2-6,0,w/2+1,h,Justification::centredRight);
            return;
        }
        int cx=w/2,k=int(pos);
        g.setColour(edge);g.fillRect(cx-3,5,6,h-10);
        for(int i=0;i<11;i++)
        {
            g.setColour(muted.withAlpha(0.45f));
            g.fillRect(cx+6,7+(h-14)*i/10,i%5==0?8:4,1);
        }
        g.setColour(edge);g.fillRoundedRectangle(float(cx-11),float(k-7),22,15,2);
        g.setGradientFill(ColourGradient(Colour(0xff8a91a1),0,float(k-6),Colour(0xff424753),0,float(k+6),false));
        g.fillRect(cx-10,k-6,20,12);
        g.setColour(light);g.fillRect(cx-9,k-1,18,2);
    }
};

#include "SculptView.h"

struct Panel : Component, FileDragAndDropTarget, DragAndDropContainer, DragAndDropTarget, Timer, ListBoxModel
{
    Engine& e;
    Preview preview;
    ThreadPool jobs{1};
    ConsoleSkin skin;
    TooltipWindow tips{this,500};
    TextEditor search;
    ListBox samples{"Samples",this};
    Array<File> sources,filtered;
    std::map<String,String> categories;
    StringArray activeTags;
    bool matchAll=true;
    File folder=samplesDir();
    int scale=500;
    bool edit=false;
    RangedAudioParameter* gesture=nullptr;
    int handle=0;
    int displayed[16]{},clipHandle=-1,dragOrigin=0;
    TextButton* playButtons[4]{};
    std::shared_ptr<Clip> draggingClip;
    Clip& shown(int index)
    {
        auto& clips=e.banks[index].clips;
        return *clips[jlimit(0,int(clips.size())-1,displayed[index])];
    }
    void setPoint(Clip& c,int point,int value)
    {
        const ScopedLock lock(e.filesLock);
        const ScopedLock audio(e.getCallbackLock());
        if(point==0) c.setBounds(jlimit(0,c.last-2,value),c.last,c.fadeIn,c.fadeOut);
        if(point==1) c.setBounds(c.first,jmax(c.first+2,value),c.fadeIn,c.fadeOut);
        if(point==2) c.setBounds(c.first,c.last,jmin(value,c.last-c.first-1-c.fadeOut),c.fadeOut);
        if(point==3) c.setBounds(c.first,c.last,c.fadeIn,value);
    }
    OwnedArray<Component> widgets;
    OwnedArray<State::SliderAttachment> sliders;
    OwnedArray<State::ButtonAttachment> buttons;
    std::unique_ptr<FileChooser> chooser;
    ComboBox presets,subPresets;
    Array<File> patches,subPatches;
    static constexpr int bankTop=112,bankHeight=116;
    TextButton fire{"FIRE"};
    int current=1,selected=0,version=-1,drag=-1,playlist=-1;
    float levels[4]{};
    String status;
    std::unique_ptr<SculptView> sculptView;
    std::unique_ptr<Component> rackView;
    int workspace=0;
    int lastSession=-1;
    void switchView(int next)
    {
        e.audition({});
        workspace=next;
        if(next==1 && (!sculptView || lastSession!=e.sessionVersion))
        {
            lastSession=e.sessionVersion;
            sculptView=std::make_unique<SculptView>(e,[this]{lastSession=e.sessionVersion;switchView(0);},
                [this]{return 4*current+selected;},[this]{return displayed[4*current+selected];});
            addChildComponent(*sculptView);sculptView->setBounds(260,37,1180,731);
            sculptView->reopen();
        }
        if(next==2 && !rackView)
        {
            rackView=e.rack.editor();
            addChildComponent(*rackView);rackView->setBounds(0,37,1440,730);
        }
        if(sculptView)sculptView->setVisible(next==1);
        if(rackView)rackView->setVisible(next==2);
        if(next==1)sculptView->toFront(false);
        if(next==2)rackView->toFront(false);
        version=-1;
    }
    const Colour bg{0xff292d36},card{0xff343945},dim{0xffb4bbca},ink{0xfff0f3f8},dark{0xff191c23};
    Panel(Engine& engine):e(engine),preview(engine)
    {
        setSize(1440,768);
        setLookAndFeel(&skin);
        addAndMakeVisible(presets); presets.setBounds(437,4,451,28);
        addAndMakeVisible(subPresets);subPresets.setBounds(302,81,397,26);
        subPresets.onChange=[this]{
            int n=subPresets.getSelectedItemIndex();
            if(isPositiveAndBelow(n,subPatches.size()))
            {
                auto file=subPatches[n];
                auto xml=parseXML(file);
                applySub(xml?ValueTree::fromXml(*xml):ValueTree(),file.getFileNameWithoutExtension());
            }
        };
        addAndMakeVisible(search);search.setBounds(9,311,240,29);
        search.setTextToShowWhenEmpty("Search: tail rifle, retro, far...",dim);
        search.onTextChange=[this]{filter();};
        addAndMakeVisible(samples);samples.setBounds(5,374,250,352);
        samples.setRowHeight(25); samples.setColour(ListBox::backgroundColourId,bg);
        samples.setMultipleSelectionEnabled(false);
        scan(folder);
        presets.onChange=[this]{
            int n=presets.getSelectedId()-1;
            if(n>=0 && n<patches.size())
                if(auto xml=parseXML(patches[n])) e.restore(ValueTree::fromXml(*xml));
        };
        addAndMakeVisible(fire); fire.setBounds(1338,47,70,62);
        fire.setColour(TextButton::buttonColourId,Colour(0xffd53121));
        fire.onStateChange=[this]{
            if(fire.isDown()){e.pressed=true; e.manual=1;}
            else if(e.pressed.exchange(false)) e.manual.fetch_or(2);
        };
        rebuild(); startTimerHz(24);
    }
    ~Panel() override {if(gesture) gesture->endChangeGesture();samples.setModel(nullptr); if(e.pressed.exchange(false)) e.manual.fetch_or(2); e.audition({}); setLookAndFeel(nullptr);}
    void scan(File dir)
    {
        folder=dir;
        activeTags.clear(); search.clear();version=-1;
        jobs.addJob([safe=SafePointer<Panel>(this),dir]{
            auto files=dir.findChildFiles(File::findFiles,true,"*.wav;*.aif;*.aiff;*.flac",File::FollowSymlinks::no);
            auto root=samplesDir();
            std::map<String,String> index;
            if(dir==root || dir.isAChildOf(root))
            {
                StringArray lines;
                root.getSiblingFile("Catalog.tsv").readLines(lines);
                for(auto& line:lines)
                {
                    auto key=line.upToFirstOccurrenceOf("\t",false,false);
                    auto rest=line.fromFirstOccurrenceOf("\t",false,false);
                    auto original=rest.fromFirstOccurrenceOf("\t",false,false);
                    if(key.isEmpty() || rest.isEmpty()) continue;
                    auto tags=rest.upToFirstOccurrenceOf("\t",false,false);
                    if(dir==root && original.isNotEmpty() && root.getChildFile(original).existsAsFile())
                        tags.clear();
                    index.emplace(root.getChildFile(key).getFullPathName(),tags);
                }
            }
            files.sort();
            MessageManager::callAsync([safe,dir,files=std::move(files),index=std::move(index)]() mutable {
                if(safe && safe->folder==dir)
                {
                    safe->sources=std::move(files);
                    safe->categories=std::move(index);
                    safe->filter();
                }
            });
        });
    }
    static bool matches(String key,const String& tags,const String& name,bool category)
    {
        key=key.toLowerCase();
        if(key=="8-bit") key="8bit";
        if(key=="tails") key="tail";
        if(key=="reflections") key="reflection";
        if(tags.containsWholeWord(key)) return true;
        if(!category && key.containsAnyOf("-0123456789") && key!="8bit")
            return name.removeCharacters(" _-").containsIgnoreCase(key.removeCharacters(" _-"));
        if(tags.isEmpty())
        {
            if(key=="tail") return !name.containsIgnoreCase("no tail") && name.containsWholeWordIgnoreCase("tail");
            if(key=="8bit") return name.removeCharacters(" _-").containsIgnoreCase(key);
            return category?name.containsWholeWordIgnoreCase(key):name.containsIgnoreCase(key);
        }
        static const String reserved=" tail acoustic designed reflection ir firearms onset body thump impact kick whoosh bullets ricochet pistol rifle shotgun mech retro scifi 8bit energy emf metal explosion texture bass bright near mid far indoor outdoor short long multi ";
        return !category && !reserved.contains(" "+key+" ") && name.containsIgnoreCase(key);
    }
    void filter()
    {
        samples.deselectAllRows();
        filtered.clearQuick();
        auto words=StringArray::fromTokens(search.getText().replace("8-bit","8bit",true)," _","");
        words.removeEmptyStrings();
        if(!status.startsWith("Rendering")) status.clear();
        auto root=samplesDir();
        auto clean=root.getChildFile("14_RETRO/Retro Hollywood/Edited");
        bool hasEdits=clean.isDirectory();
        for(auto& f:sources)
        {
            auto name=f.getFileName();
            if(name.startsWith("._")) continue;
            if(hasEdits && f.getParentDirectory()==clean.getParentDirectory() && (name.startsWithChar('R') || name.startsWithChar('G'))
               && name.substring(1,3).containsOnly("0123456789") && name.substring(3,4)=="-") continue;
            auto it=categories.find(f.getFullPathName());
            if(it!=categories.end() && it->second.isEmpty()) continue;
            auto tags=it==categories.end()?String():it->second;
            auto test=[&](const String& key){return matches(key,tags,name,true);};
            if(!std::all_of(words.begin(),words.end(),[&](const String& key){return matches(key,tags,name,false);})) continue;
            if(!activeTags.isEmpty() && !(matchAll?std::all_of(activeTags.begin(),activeTags.end(),test)
                                                  :std::any_of(activeTags.begin(),activeTags.end(),test))) continue;
            filtered.add(f);
        }
        samples.updateContent();samples.repaint();
    }
    int getNumRows() override {return filtered.size();}
    void paintListBoxItem(int row,Graphics& g,int w,int h,bool active) override
    {
        if(row>=filtered.size()) return;
        g.fillAll(active?Colour(0xff565e70):row%2?card:bg);
        g.setColour(active?ink:Colour(0xffd2d7e1));g.setFont(FontOptions(13));
        g.drawText(filtered[row].getFileName(),8,0,w-14,h,Justification::centredLeft);
    }
    String getTooltipForRow(int row) override
    {
        if(!isPositiveAndBelow(row,filtered.size())) return {};
        auto path=filtered[row].getFullPathName();
        auto it=categories.find(path);
        return it==categories.end()?path:it->second+"\n"+path;
    }
    var getDragSourceDescription(const SparseSet<int>& rows) override
    {
        return rows.size()?var(filtered[rows[0]].getFullPathName()):var();
    }
    bool isInterestedInDragSource(const SourceDetails& d) override {return d.sourceComponent==&samples;}
    void itemDropped(const SourceDetails& d) override
    {
        e.audition({});
        auto p=d.localPosition;
        if(p.x>=260 && (workspace==1 || p.x<876)) filesDropped({d.description.toString()},p.x,p.y);
    }
    void listBoxItemClicked(int row,const MouseEvent&) override
    {
        if(row>=0 && row<filtered.size()) e.audition(e.decode(filtered[row]));
    }
    void listBoxItemDoubleClicked(int row,const MouseEvent&) override { insertRow(row); }
    void insertRow(int row)
    {
        e.audition({});
        if(row<0 || row>=filtered.size())return;
        if(workspace==1) sculptView->read(filtered[row]);
        else if(workspace==0) add(current*4+selected,{filtered[row]});
    }
    void refresh()
    {
        const ScopedLock l(e.filesLock);
        patches=library().findChildFiles(File::findFiles,true,"*.krz");
        patches.sort();
        presets.clear(dontSendNotification);
        for(int i=0;i<patches.size();i++) presets.addItem(patches[i].getFileNameWithoutExtension(),i+1);
        presets.setText(e.title,dontSendNotification);
        subPatches=subLibrary(current).findChildFiles(File::findFiles,false,"*.krzl");
        subPatches.sort();
        subPresets.clear(dontSendNotification);
        for(int i=0;i<subPatches.size();i++) subPresets.addItem(subPatches[i].getFileNameWithoutExtension(),i+1);
        subPresets.setTextWhenNothingSelected(names[current]+" sub-presets");
        subPresets.setText(e.subTitles[current],dontSendNotification);
        subPresets.setTooltip("Load "+names[current]+" only");
    }
    void applySub(const ValueTree& t,const String& name)
    {
        if(!e.loadSub(current,t,name))
        {
            status="Invalid layer or missing audio";
            refresh();
            return;
        }
        for(int j=current*4;j<current*4+4;j++) displayed[j]=0;
        selected=0;
        status.clear();
    }
    void saveSub()
    {
        int i=current;
        auto dir=subLibrary(i);
        if(dir.createDirectory().failed()){status="Cannot create sub-preset folder";return;}
        chooser=std::make_unique<FileChooser>("Save "+names[i]+" sub-preset",dir,"*.krzl",true);
        chooser->launchAsync(FileBrowserComponent::saveMode|FileBrowserComponent::canSelectFiles|
                            FileBrowserComponent::warnAboutOverwriting,
            [safe=SafePointer<Panel>(this),dir,i](const FileChooser& fc){
                if(!safe || fc.getResult()==File()) return;
                auto file=fc.getResult().withFileExtension("krzl");
                if(file.getParentDirectory()!=dir){safe->status="Save inside "+names[i]+" folder";return;}
                auto& engine=safe->e;
                auto t=Engine::subPreset(engine.snapshot(),i);
                if(!t.createXml()->writeTo(file)){safe->status="Sub-preset save failed";return;}
                const ScopedLock l(engine.filesLock);
                engine.subTitles[i]=file.getFileNameWithoutExtension();
                safe->refresh();
                safe->version=-1;
                safe->status=names[i]+" saved";
            });
    }
    TextButton* button(String text,int x,int y,int w,int h,std::function<void()> fn,String id={})
    {
        auto b=new TextButton(text);
        widgets.add(b); addAndMakeVisible(b); b->setBounds(x,y,w,h);
        b->onClick=std::move(fn);
        if(id.isNotEmpty())
        {
            b->setClickingTogglesState(true);
            buttons.add(new State::ButtonAttachment(e.state,id,*b));
        }
        return b;
    }
    void dial(String id,String text,int x,int y,int w,Colour colour,int size=48)
    {
        auto label=new Label({},text);
        widgets.add(label); addAndMakeVisible(label); label->setBounds(x,y,w,19);
        label->setFont(FontOptions(12)); label->setJustificationType(Justification::centred);
        label->setColour(Label::textColourId,dim);
        auto s=new Slider(Slider::RotaryHorizontalVerticalDrag,Slider::NoTextBox);
        widgets.add(s); addAndMakeVisible(s); s->setBounds(x,y+17,w,size);
        s->setPopupDisplayEnabled(true,true,this);
        s->setTooltip(e.state.getParameter(id)->getName(80));
        s->setColour(Slider::rotarySliderFillColourId,colour);
        s->setColour(Slider::thumbColourId,ink);
        sliders.add(new State::SliderAttachment(e.state,id,*s));
    }
    void choose(int index,int slot=-1)
    {
        bool save=index==-1;
        auto dir=library();
        if(save) dir.createDirectory();
        chooser=std::make_unique<FileChooser>(save?"Save preset":index==-2?"Load impulse response":"Add samples",
            save?dir:folder,save?"*.krz":"*.wav;*.aif;*.aiff;*.flac",save);
        chooser->launchAsync(FileBrowserComponent::canSelectFiles | (save?
            FileBrowserComponent::saveMode|FileBrowserComponent::warnAboutOverwriting:
            FileBrowserComponent::openMode|(index>=0?FileBrowserComponent::canSelectMultipleItems:0)),
            [this,index,slot](const FileChooser& fc)
            {
                e.audition({});
                auto result=fc.getResults();
                if(result.isEmpty()) return;
                if(index==-1)
                {
                    auto file=result[0].withFileExtension("krz");
                    auto t=e.snapshot();
                    t.setProperty("title",file.getFileNameWithoutExtension(),nullptr);
                    if(t.createXml()->writeTo(file))
                    {
                        const ScopedLock l(e.filesLock);
                        e.title=file.getFileNameWithoutExtension(); refresh(); status="Saved";
                    }
                    else status="Save failed";
                }
                else if(index==-2) e.setIR(result[0].getFullPathName());
                else if(slot>=0)
                {
                    Bank b;
                    { const ScopedLock l(e.filesLock); b.clips=e.banks[index].clips; }
                    auto clip=e.decode(result[0]);
                    if(slot<(int)b.clips.size() && clip->data.getNumSamples())
                    {
                        auto& old=*b.clips[slot];
                        clip->exportId=old.exportId;
                        if(!old.data.getNumSamples() && old.last>0)
                            clip->setBounds(old.first,old.last,old.fadeIn,old.fadeOut);
                        b.clips[slot]=std::move(clip);
                        displayed[index]=slot;
                        e.replace(index,std::move(b));
                    }
                    else status="Cannot relink sample";
                }
                else add(index,result);
            },save?nullptr:&preview);
    }
    void transfer(std::shared_ptr<wwise::Export> job,bool send,bool overwrite=false)
    {
        if(jobs.getNumJobs()){status="Busy, try export again shortly";return;}
        status=send?"Updating Wwise...":"Preparing Wwise preview...";
        auto patch=send?ValueTree():e.snapshot();
        jobs.addJob([safe=SafePointer<Panel>(this),job,send,overwrite,patch]{
            String error;
            try
            {
                if(!send) job->prepare(patch);
                job->run(send,overwrite);
            }
            catch(const String& message){error=message;}
            catch(const std::exception& ex){error=String::fromUTF8(ex.what());}
            catch(...){error="Unexpected export error";}
            MessageManager::callAsync([safe,job,send,error]{
                if(!safe) return;
                if(error.isNotEmpty())
                {
                    safe->status="Wwise export stopped";
                    AlertWindow::showMessageBoxAsync(MessageBoxIconType::WarningIcon,"Wwise",error+
                        (send?"\nCheck Wwise for partial changes before retrying.":""),"OK",safe.getComponent());
                    return;
                }
                if(send)
                {
                    safe->status="Wwise: Play_"+job->name+" / "+String(job->media)+" WAVs imported";
                    return;
                }
                safe->status="Wwise preview";
                auto* dialog=new AlertWindow("Send to Wwise","Review changes before transfer. Save the Wwise project after export.",
                                             MessageBoxIconType::NoIcon,safe.getComponent());
                dialog->addTextBlock(job->report);
                if(job->conflicts.isNotEmpty())
                {
                    dialog->addTextBlock("Changed in both projects (Wwise -> Shooter):\n"+job->conflicts);
                    dialog->addButton("Keep Wwise",1);
                    dialog->addButton("Use Shooter",2);
                }
                else dialog->addButton("Send",1,KeyPress(KeyPress::returnKey));
                dialog->addButton("Cancel",0,KeyPress(KeyPress::escapeKey));
                dialog->enterModalState(true,ModalCallbackFunction::create([safe,job](int result){
                    if(safe && result) safe->transfer(job,true,result==2);
                    else if(safe) safe->status="Cancelled";
                }),true);
            });
        });
    }
    void wwiseDialog()
    {
        auto* dialog=new AlertWindow("Send to Wwise","Wwise 2025.1  /  WAAPI HTTP 127.0.0.1:8090\nReuse the export name to update linked objects in this project.",
                                     MessageBoxIconType::NoIcon,this);
        auto title=e.title.replaceCharacter(' ','_').retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-");
        dialog->addTextEditor("weapon",title.substring(0,60),"Export name");
        dialog->addTextEditor("destination","\\Containers\\Default Work Unit","Container destination (first export)");
        dialog->addButton("Preview",1,KeyPress(KeyPress::returnKey));
        dialog->addButton("Cancel",0,KeyPress(KeyPress::escapeKey));
        dialog->enterModalState(true,ModalCallbackFunction::create([safe=SafePointer<Panel>(this),dialog](int result){
            if(!safe || !result) return;
            auto job=std::make_shared<wwise::Export>();
            job->name=dialog->getTextEditorContents("weapon").trim();
            job->destination=dialog->getTextEditorContents("destination").trim();
            safe->transfer(job,false);
        }),true);
    }
    void exportMenu()
    {
        if(jobs.getNumJobs()){status="Busy, try export again shortly";return;}
        PopupMenu m;
        m.addItem(1,"WAV    /    Mix");
        m.addItem(2,"WAV    /    Mix + four stereo layers");
        m.addItem(3,"Five variations    /    Mix");
        m.addItem(4,"Five variations    /    Mix + layers");
        m.addSeparator();
        m.addItem(5,"Send to Wwise...");
        m.showMenuAsync({},[safe=SafePointer<Panel>(this)](int id){
            if(!safe || !id) return;
            if(id==5){safe->wwiseDialog();return;}
            safe->chooser=std::make_unique<FileChooser>("Export WAVs to folder");
            safe->chooser->launchAsync(FileBrowserComponent::openMode|FileBrowserComponent::canSelectDirectories,
                [safe,id](const FileChooser& fc){
                    auto dir=fc.getResult();
                    if(!safe || !dir.isDirectory()) return;
                    safe->status="Rendering...";
                    auto rate=safe->e.getSampleRate();
                    safe->jobs.addJob([safe,id,dir,rate,t=safe->e.snapshot()]{
                        auto result=renderPatch(t,dir,id%2==0,id>2?5:1,rate>0?rate:48000);
                        MessageManager::callAsync([safe,result]{if(safe) safe->status=result;});
                    });
                });
        });
    }
    void add(int i,const Array<File>& files)
    {
        Bank b;
        {const ScopedLock l(e.filesLock); b.clips=e.banks[i].clips;}
        for(auto f:files)
        {
            if(b.clips.size()>=5) break;
            auto c=e.decode(f);
            if(c->data.getNumSamples()) b.clips.push_back(c);
            else status="Cannot read "+f.getFileName();
        }
        e.replace(i,std::move(b));
    }
    void showPlaylist(int i)
    {
        auto& clips=e.banks[i].clips;
        int count=int(clips.size());
        auto backdrop=new Label();
        widgets.add(backdrop); addAndMakeVisible(backdrop);
        backdrop->setBounds(getLocalBounds());
        backdrop->setColour(Label::backgroundColourId,dark.withAlpha(0.8f));
        auto line=[&](String text,int y,Colour colour){
            auto row=new Label({},text);
            widgets.add(row); addAndMakeVisible(row);
            row->setBounds(225,y,990,54);
            row->setBorderSize(BorderSize<int>(4,16,4,505));
            row->setColour(Label::backgroundColourId,card);
            row->setColour(Label::textColourId,colour);
            row->setFont(FontOptions(15));
            return row;
        };
        line(names[i/4].toUpperCase()+"   /   BANK "+String(i%4+1)+"   /   PLAYLIST     "+String(count)+" / 5",177,accents[i/4]);
        button("ADD FILES",935,188,115,31,[this,i]{choose(i);})->setEnabled(count<5);
        button("DONE",1060,188,140,31,[this]{e.audition({});playlist=-1;version=-1;});
        for(int n=0;n<5;n++)
        {
            int y=235+58*n;
            String prefix=String(n+1)+"     ";
            if(n>=count){line(prefix+"Empty",y,dim);continue;}
            auto clip=clips[n];
            bool ok=clip->data.getNumSamples()>0;
            line(prefix+(ok?"":"MISSING    ")+clip->file.getFileName(),y,ok?ink:accents[2])->setTooltip(clip->file.getFullPathName());
            auto move=[this,i,n](int step){
                const ScopedLock lock(e.filesLock);
                Bank b; b.clips=e.banks[i].clips;
                if(n>=int(b.clips.size()) || n+step>=int(b.clips.size())) return;
                if(step)
                {
                    std::swap(b.clips[n],b.clips[n+step]);
                    if(displayed[i]==n) displayed[i]+=step;
                    else if(displayed[i]==n+step) displayed[i]=n;
                }
                else
                {
                    b.clips.erase(b.clips.begin()+n);
                    if(displayed[i]>n) --displayed[i];
                }
                e.audition({});
                e.replace(i,std::move(b));
            };
            button("EDIT",723,y+11,68,32,[this,i,n]{e.audition({});displayed[i]=n;playlist=-1;version=-1;})->setEnabled(ok);
            button("PLAY",797,y+11,66,32,[this,clip,i]{e.audition(clip,i);})->setEnabled(ok);
            button("UP",869,y+11,49,32,[move]{move(-1);})->setEnabled(n>0);
            button("DOWN",924,y+11,65,32,[move]{move(1);})->setEnabled(n+1<count);
            button(ok?"REPLACE":"RELINK",995,y+11,100,32,[this,i,n]{choose(i,n);});
            button("REMOVE",1101,y+11,99,32,[move]{move(0);});
        }
        line(e.players[i].random?"Random playback":"Round robin   /   Plays from top to bottom",525,dim);
        button("STOP",935,536,115,31,[this]{e.audition({});});
        button("CLEAR BANK",1060,536,140,31,[this,i]{e.audition({});e.replace(i,{});})->setEnabled(count>0);
    }
    void rebuild()
    {
        const ScopedLock lock(e.filesLock);
        sliders.clear(); buttons.clear(); widgets.clear();
        button("SAVE",1133,5,57,26,[this]{choose(-1);});
        button("INIT",1074,5,54,26,[this]{e.restore(e.defaults);});
        button("REFRESH",1195,5,73,26,[this]{refresh();});
        button("EXPORT",1273,5,73,26,[this]{exportMenu();});
        for(int n:{-1,1}) button(n<0?"<":">",n<0?403:893,5,29,26,[this,n]{
            int count=patches.size();
            if(count) presets.setSelectedItemIndex((presets.getSelectedItemIndex()+n+count)%count);
        });
        for(int n:{-1,1}) button(n<0?"<":">",n<0?268:704,81,29,26,[this,n]{
            int count=subPatches.size();
            int index=subPresets.getSelectedItemIndex();
            if(count==1 && index==0) subPresets.onChange();
            else if(count) subPresets.setSelectedItemIndex(index<0?(n<0?count-1:0):(index+n+count)%count,sendNotificationSync);
        })->setEnabled(!subPatches.isEmpty());
        button("INIT",740,81,57,26,[this]{applySub(Engine::subPreset(e.defaults,current),{});})
            ->setTooltip("Reset "+names[current]+" only");
        button("SAVE",802,81,60,26,[this]{saveSub();})->setTooltip("Save "+names[current]+" only");
        button("LIBRARY",9,47,117,27,[this]{scan(samplesDir());});
        button("FOLDER...",132,47,117,27,[this]{
            chooser=std::make_unique<FileChooser>("Browse sample folder",folder);
            chooser->launchAsync(FileBrowserComponent::openMode|FileBrowserComponent::canSelectDirectories,
                [this](const FileChooser& fc){if(fc.getResult().isDirectory()) scan(fc.getResult());});
        });
        StringArray tags{"Onset","Body","Thump","Tail","Acoustic","Designed","Firearms","Pistol","Rifle",
                         "Shotgun","Bullets","Ricochet","Mech","Impact","Kick","Energy","EMF","SciFi",
                         "Retro","8-bit","Whoosh","Metal","Explosion","IR","Texture","Bass","Bright"};
        for(int i=0;i<tags.size();i++)
        {
            auto key=tags[i];
            auto b=button(key.toUpperCase(),9+i%3*81,82+i/3*25,78,22,[this,key]{
                if(activeTags.contains(key)) activeTags.removeString(key);
                else activeTags.add(key);
                filter();version=-1;
            });
            if(key=="Bullets") b->setTooltip("Bullet pass-bys only");
            if(key=="Tail") b->setTooltip("Isolated reflections and designed tails");
            if(key=="Acoustic") b->setTooltip("Recorded decay after the direct shot");
            if(key=="Designed") b->setTooltip("Creative tails");
            if(key=="IR") b->setTooltip("Impulse responses for convolution");
            if(key=="Retro") b->setTooltip("Hollywood gunshots and ricochets / 1930s and 1940s");
            if(activeTags.contains(key)) b->setColour(TextButton::buttonColourId,Colour(0xff717b92));
        }
        button(matchAll?"MATCH ALL":"MATCH ANY",9,345,116,24,[this]{matchAll=!matchAll;filter();version=-1;});
        button("CLEAR FILTERS",131,345,118,24,[this]{activeTags.clear();search.clear();matchAll=true;filter();version=-1;});
        button("STOP",9,733,66,26,[this]{e.audition({});});
        button(workspace==1?String("LOAD IN SCULPT"):"ADD TO BANK "+String(selected+1),82,733,167,26,[this]{insertRow(samples.getSelectedRow());});
        button("BURST",1326,115,93,26,{},"Burst");
        dial("RPM","FIRE RATE",1329,147,86,dim,63);
        dial("Jitter","JITTER",1241,168,67,dim,42);
        dial("Charge","CHARGE",1169,168,67,dim,42);
        for(int n:{-1,1}) button(n<0?"-":"+",n<0?899:1008,192,28,24,[this,n]{scale=jlimit(125,4000,n<0?scale*2:scale/2);});
        auto colour=accents[current];
        auto tab=[&](int i,int x,int y,int w,int h){
            auto b=button(names[i].toUpperCase(),x,y,w,h,[this,i]{current=i;selected=0;edit=false;version=-1;});
            if(y==48) b->setComponentID("tab");
            b->setColour(TextButton::buttonColourId,i==current?accents[i]:accents[i].darker(0.23f));
            b->setColour(TextButton::textColourOffId,i==current && i!=1?dark:ink);
        };
        for(int i=0;i<=4;i++)
        {
            int x=888+i*109;
            auto s=new Slider(Slider::LinearVertical,Slider::NoTextBox);
            widgets.add(s);addAndMakeVisible(s);s->setBounds(x+42,295,36,117);
            sliders.add(new State::SliderAttachment(e.state,i==4?String("Master"):layer(i)+"Gain",*s));
            if(i==4) continue;
            tab(i,x,245,102,23);
            auto l=layer(i);
            button("M",x+23,414,26,22,{},l+"Mute");
            button("S",x+53,414,26,22,{},l+"Solo");
            dial(l+"Send","REVERB",x,444,51,dim,40);
            dial(l+"Pan","PAN",x+52,444,50,dim,40);
            for(int j=0;j<(i==3?4:3);j++)
            {
                auto fx=new Slider(Slider::LinearHorizontal,Slider::NoTextBox);
                widgets.add(fx);addAndMakeVisible(fx);fx->setBounds(x+2,502+19*j,98,18);
                fx->setName(j==3?"DUCK":j==2?"HPF":j?"LPF":"DRIVE");
                if(j==3) fx->setTooltip("Tail ducking by Body and Thump / maximum reduction in dB");
                fx->setColour(Slider::trackColourId,accents[i]);
                fx->setPopupDisplayEnabled(true,false,this);
                sliders.add(new State::SliderAttachment(e.state,j==3?String("TailDuck"):l+(j==2?"HighPass":j?"Filter":"Drive"),*fx));
            }
        }
        for(int i=0;i<4;i++)
        {
            tab(i,265+122*i,48,129,30);
            int y=bankTop+i*bankHeight,j=current*4+i;
            auto k=bank(j);
            auto& clips=e.banks[j].clips;
            int count=int(clips.size());
            displayed[j]=jlimit(0,jmax(0,count-1),displayed[j]);
            for(int d:{-1,1})
            {
                auto arrow=button(d<0?"<":">",d<0?332:395,y+4,23,22,[this,j,count,d]{
                    e.audition({});
                    selected=j%4;
                    displayed[j]=(displayed[j]+count+d)%count;
                    version=-1;
                });
                arrow->setEnabled(count>1);
                arrow->setTooltip(d<0?"Previous sample":"Next sample");
            }
            if(count && shown(j).rate>0)
            {
                auto clip=clips[displayed[j]];
                int values[]{clip->first,clip->fadeIn,clip->fadeOut,clip->last};
                StringArray titles{"IN","FI","FO","OUT"};
                StringArray hints{"Start","Fade in","Fade out","End (exclusive)"};
                for(int n=0;n<4;n++)
                {
                    auto field=new Label({},String(values[n]));
                    widgets.add(field);addAndMakeVisible(field);
                    field->setBounds(278+n*75,y+92,73,20);
                    field->setEditable(false,true);
                    field->setFont(FontOptions(11.5f));
                    field->setJustificationType(Justification::centred);
                    field->setColour(Label::backgroundColourId,dark);
                    field->setColour(Label::textColourId,ink);
                    field->setTooltip(hints[n]+" in samples. Double-click to enter a value.");
                    auto prefix=titles[n]+" ";
                    field->setText(prefix+String(values[n]),dontSendNotification);
                    field->onEditorShow=[field,n,values]{
                        auto editor=field->getCurrentTextEditor();
                        editor->setInputRestrictions(8,"0123456789");
                        editor->setText(String(values[n]),false);editor->selectAll();
                    };
                    field->onTextChange=[this,field,clip,n,j]{
                        auto value=field->getText();
                        if(value.isNotEmpty() && value.containsOnly("0123456789"))
                            setPoint(*clip,n==0?0:n==3?1:n+1,value.getIntValue());
                        selected=j%4;version=-1;
                    };
                }
            }
            button("+",523,y+4,25,22,[this,j]{choose(j);});
            button("...",551,y+4,27,22,[this,j]{selected=j%4;playlist=j;version=-1;});
            button("TRIM",592,y+93,63,22,{},k+"Trim");
            button("RND",714,y+93,63,22,{},k+"Random");
            button("M",831,y+28,25,23,{},k+"Mute");
            button("S",831,y+56,25,23,{},k+"Solo");
            auto play=playButtons[i]=button("",831,y+92,25,23,[this,j]{
                const ScopedLock l(e.filesLock);
                auto& list=e.banks[j].clips;
                if(e.previewBank.load()==j) e.audition({});
                else if(displayed[j]<int(list.size())) e.audition(list[displayed[j]],j);
            });
            play->setComponentID("preview");
            play->setTooltip("Play / stop displayed sample");
            play->setEnabled(count && shown(j).rate>0);
            dial(k+"Speed","SPEED",582,y+3,84,colour,72);
            dial(k+"Level","LEVEL",704,y+3,84,colour,72);
        }
        button(edit?(current==3?"REVERB":"SYNTH"):"CHANNEL",766,48,96,26,[this]{edit=!edit;version=-1;});
        button("EDIT ENVELOPES",1314,584,118,20,[this]{
            CallOutBox::launchAsynchronously(std::make_unique<shooter::BankEnvelopeEditor>(
                e.state,current*4+selected,
                names[current].toUpperCase()+"  /  BANK "+String(selected+1)+"   LEVEL & SPEED ENVELOPES",
                accents[current]),Rectangle<int>(1314,584,118,20),this);
        })->setTooltip("Edit multipoint Level and Speed envelopes, bank variation and random start");
        auto l=layer(current);
        if(edit)
        {
            dial(l+"Delay","OFFSET ms",285,628,110,colour,78);
            dial(l+"HighPass","HIGH PASS",399,628,110,colour,78);
            dial(l+"Filter","LOW PASS",513,628,110,colour,78);
            dial(l+"Drive","DRIVE",627,628,110,colour,78);
            dial(l+"Send","REVERB",741,628,110,colour,78);
        }
        else if(current<3)
        {
            StringArray synth{"Synth","Hz","Sweep","Length","FM","Ratio"};
            StringArray titles{"GAIN","BASE Hz","SWEEP","DECAY ms","FM","RATIO"};
            int xs[]{777,266,342,777,266,342},ys[]{681,604,604,604,681,681};
            for(int n=0;n<6;n++) dial(l+synth[n],titles[n],xs[n],ys[n],77,colour,55);
            button("EDIT SYNTH",756,582,114,20,[this,colour]{
                CallOutBox::launchAsynchronously(std::make_unique<shooter::SynthEditor>(e.state,current,colour),
                    Rectangle<int>(756,582,114,20),this);
            })->setTooltip("Edit the specialized "+names[current]+" synth");
        }
        else
        {
            button("LOAD IR",452,690,105,30,[this]{choose(-2);});
            button("CLEAR",566,690,94,30,[this]{e.setIR({});});
        }
        button(workspace==1?"SHOOTER":"SCULPT",930,5,80,26,[this]{switchView(workspace==1?0:1);})
            ->setColour(TextButton::buttonColourId,accents[1].darker(.32f));
        button(workspace==2?"BACK":"FX",1014,5,55,26,[this]{switchView(workspace==2?0:2);});
        if(workspace==1)
        {
            sculptView->toFront(false);
            presets.setEnabled(false);
            for(auto w:widgets) if(w->getY()<37 && (w->getX()<930 || w->getX()>1069))w->setEnabled(false);
        }
        else presets.setEnabled(true);
        if(workspace==2)rackView->toFront(false);
        for(auto w:widgets)if(w->getY()>=37 && (workspace==2 || (workspace==1 && w->getX()>=260)))w->setVisible(false);
        fire.setVisible(workspace!=1);
        if(workspace==2){fire.setBounds(734,49,60,30);fire.toFront(false);}
        else fire.setBounds(1338,47,70,62);
        subPresets.setVisible(workspace==0);
        samples.setVisible(workspace!=2);
        search.setVisible(workspace!=2);
        if(playlist>=0) showPlaylist(playlist);
        repaint();
    }
    void timerCallback() override
    {
        if(workspace==1 && lastSession!=e.sessionVersion)switchView(1);
        if(version!=e.revision.load())
        {
            const ScopedLock l(e.filesLock);
            version=e.revision; refresh(); rebuild();
        }
        if(workspace!=0)return;
        for(int i=0;i<4;i++)
        {
            levels[i]=jmax(levels[i]*0.89f,e.meter[i].exchange(0));
            playButtons[i]->setToggleState(e.previewBank.load()==current*4+i,dontSendNotification);
        }
        repaint();
    }
    void paint(Graphics& g) override
    {
        const ScopedLock lock(e.filesLock);
        g.fillAll(bg);
        auto text=[&](String s,int x,int y,int w,int h,Colour c,float size){
            g.setColour(c); g.setFont(FontOptions(size,Font::bold)); g.drawText(s,x,y,w,h,Justification::centredLeft);
        };
        auto centre=[&](String s,int x,int y,int w,int h,Colour c,float size){
            g.setColour(c);g.setFont(FontOptions(size,Font::bold));g.drawText(s,x,y,w,h,Justification::centred);
        };
        auto panel=[&](int x,int y,int w,int h,Colour c){
            g.setGradientFill(ColourGradient(c.brighter(0.06f),0,float(y),c,0,float(y+h),false));
            g.fillRect(x,y,w,h);g.setColour(dark);g.drawRect(x,y,w,h);
        };
        panel(0,0,1440,37,dark);
        panel(0,37,260,731,card);
        panel(260,37,616,542,card);
        panel(260,579,616,189,bg);
        panel(876,37,564,199,bg);
        panel(876,236,564,343,card);
        panel(876,579,564,189,bg);
        text("SHOOTER 02",14,0,130,37,ink,21);
        centre("S K I I",1352,0,83,37,ink,18);
        int missing=0;
        for(auto& b:e.banks) for(auto& c:b.clips) if(!c->data.getNumSamples()) ++missing;
        text(missing?String(missing)+" missing samples":status.isEmpty()?String("v")+JucePlugin_VersionString:status,
            147,0,240,37,missing?accents[2]:dim,13);
        if(workspace!=0)return;
        panel(891,48,417,123,dark);
        for(int n=0;n<10;n++)
        {
            int x=899+n*40;
            text(String(scale*n/10),x,49,39,19,dim,11);
            g.setColour(card);g.drawVerticalLine(x,69,166);
        }
        text("ms",1284,49,22,19,dim,11);
        centre(String(scale)+" ms",928,192,79,24,ink,13);
        centre("MASTER",1324,245,102,23,ink,13);
        centre(String(float(e.master),1)+" dB",1324,270,102,24,dim,14);
        centre("MIDI",1324,444,102,23,dim,12);
        centre("60   ALL",1324,471,102,21,ink,13);
        centre("61 - 64",1324,497,102,21,ink,13);
        centre("LAYERS",1324,518,102,21,dim,12);
        auto wave=[&](Clip& c,int x,int y,int w,int h,Colour colour,float start=0,float stop=1){
            g.setColour(colour);
            for(int a=0;a<w;a++)
            {
                int lo=jlimit(0,4095,int(4096*(start+(stop-start)*a/w)));
                int hi=jlimit(lo+1,4096,int(4096*(start+(stop-start)*(a+1)/w)));
                float height=jmin(1.f,*std::max_element(c.peaks.begin()+lo,c.peaks.begin()+hi))*h;
                g.drawVerticalLine(x+a,y-height,y+height+0.5f);
            }
        };
        float maxLevel=0;
        for(int i=0;i<4;i++)
        {
            auto c=accents[i];
            int y=98,x=899+jmin(398,int(e.strips[i].delay*400/scale));
            for(int j=4*i;j<4*i+4;j++)
                if(!e.banks[j].clips.empty())
                {
                    auto& sample=shown(j);
                    auto& p=e.players[j];
                    if(sample.rate>0 && sample.data.getNumSamples() && !p.mute)
                    {
                        Voice v;
                        e.configure(v,sample,j,p.speed);
                        float from=float(v.pos/sample.data.getNumSamples());
                        float length=float(v.end)/sample.data.getNumSamples()-from;
                        if(length<=0) continue;
                        double width=400000.0*sample.data.getNumSamples()*length/sample.rate/p.speed/scale;
                        int w=jmin(1299-x,jmax(1,int(width)));
                        wave(sample,x,y,w,28,c.withAlpha(0.78f),from,from+length*float(jmin(1.0,w/width)));
                    }
                }
            int marker=125+i*11;
            g.setColour(c); g.fillRect(x,marker,2,10);g.fillRect(jmin(1221,x),marker,78,10);
            centre(names[i].toUpperCase()+" "+String(float(e.strips[i].delay),0),jmin(1221,x),marker,78,10,dark,10);
            int mx=888+i*109;
            centre(String(float(e.strips[i].gain),1)+" dB",mx,270,102,24,dim,14);
            maxLevel=jmax(maxLevel,levels[i]);
            g.setColour(dark);g.fillRect(mx+25,302,12,103);
            int h=jlimit(0,103,int(103+Decibels::gainToDecibels(levels[i])*1.9f));
            g.setColour(levels[i]>1?Colours::red:c);g.fillRect(mx+26,405-h,10,h);
            g.setColour(dark);g.drawVerticalLine(mx+105,244,568);
            auto& b=e.banks[current*4+i];
            y=bankTop+i*bankHeight;
            auto accent=accents[current];
            g.setColour(bg);g.fillRect(262,y,612,bankHeight-1);
            if(selected==i){g.setColour(accent);g.fillRect(262,y,3,bankHeight-1);}
            text("BANK "+String(i+1),277,y+3,54,23,selected==i?accent:dim,12);
            int j=current*4+i;
            int count=int(b.clips.size());
            centre(String(count?jmin(count,displayed[j]+1):0)+"/"+String(count),355,y+3,40,23,ink,12);
            panel(277,y+30,300,83,Colour(0xff20242c));
            if(b.clips.empty()) centre("DRAG AND DROP SAMPLES HERE",277,y+30,300,83,dim,12);
            else
            {
                auto& sample=shown(j);
                text(sample.file.getFileName(),422,y+3,98,23,sample.rate?ink:accents[2],12);
                if(!sample.data.getNumSamples()) continue;
                wave(sample,278,y+61,298,27,accent);
                auto px=[&](int n){return 278+roundToInt(297.0*n/sample.data.getNumSamples());};
                int left=px(sample.first),right=px(sample.last);
                int fi=px(sample.first+sample.fadeIn),fo=px(sample.last-sample.fadeOut);
                g.setColour(bg.withAlpha(0.82f));
                g.fillRect(278,y+31,left-278,60);
                g.fillRect(right,y+31,576-right,60);
                g.setColour(ink);
                g.drawLine(float(left),y+87.f,float(fi),y+36.f,1.5f);
                g.drawLine(float(right),y+87.f,float(fo),y+36.f,1.5f);
                for(int x:{fi,fo}) g.fillEllipse(x-4.f,y+32.f,8,8);
                for(int x:{left,right}) g.fillRect(x-4,y+83,8,8);
            }
        }
        g.setColour(dark);g.fillRect(1349,302,12,103);
        int h=jlimit(0,103,int(103+(Decibels::gainToDecibels(maxLevel)+float(e.master))*1.9f));
        g.setColour(dim);g.fillRect(1350,405-h,10,h);
        centre(names[current].toUpperCase()+"    /    BANK "+String(selected+1)+"    /    ENVELOPES",878,587,428,26,ink,13);
        int slot=current*4+selected;
        auto& envPlayer=e.players[slot];
        for(int lane=0;lane<2;lane++)
        {
            bool speed=lane==1;
            auto env=(speed?envPlayer.spdEnv:envPlayer.levEnv).capture();
            bool bypass=speed?envPlayer.fixedSpeed>0:envPlayer.fixedLevel>0;
            int rx=940,ry=speed?681:613,rw=484,rh=54;
            text(speed?"SPEED":"LEVEL",884,ry+7,52,16,ink,12);
            text(bypass?"FIXED":speed?"0.25-4x":"gain",884,ry+25,52,14,dim,10);
            panel(rx,ry,rw,rh,Colour(0xff20242c));
            g.setColour(card);
            for(int i=1;i<4;i++)
            {
                g.drawVerticalLine(rx+i*rw/4,float(ry+1),float(ry+rh-1));
                g.drawHorizontalLine(ry+i*rh/4,float(rx+1),float(rx+rw-1));
            }
            if(speed)
            {
                int oneY=ry+roundToInt(float(rh)*(1.f-shooter::speedValueToNorm(1.f)));
                g.setColour(dim.withAlpha(0.4f));
                g.drawHorizontalLine(oneY,float(rx+1),float(rx+rw-1));
            }
            Path line,fill;
            for(int px=0;px<=rw;px++)
            {
                float u=float(px)/float(rw);
                float v=env.eval(u);
                float n=speed?shooter::speedValueToNorm(v):jlimit(0.f,1.f,v);
                float py=float(ry+rh)-1.f-float(rh-2)*n;
                float fx=float(rx+px);
                if(!px){line.startNewSubPath(fx,py);fill.startNewSubPath(fx,float(ry+rh-1));fill.lineTo(fx,py);}
                else {line.lineTo(fx,py);fill.lineTo(fx,py);}
            }
            fill.lineTo(float(rx+rw),float(ry+rh-1));fill.closeSubPath();
            Colour curve=bypass?dim.withAlpha(.4f):speed?Colour(0xffb0d7ec):accents[current];
            g.setColour(curve.withAlpha(0.14f));g.fillPath(fill);
            g.setColour(curve);g.strokePath(line,PathStrokeType(1.6f));
            for(int k=0;k<shooter::envPoints;k++)
            {
                float n=speed?shooter::speedValueToNorm(env.v[k]):jlimit(0.f,1.f,env.v[k]);
                float x=float(rx)+float(rw)*env.t[k];
                float y=float(ry+rh)-1.f-float(rh-2)*n;
                g.setColour(dark);g.fillEllipse(x-2.5f,y-2.5f,5.f,5.f);
                g.setColour(curve);g.drawEllipse(x-2.5f,y-2.5f,5.f,5.f,1.2f);
            }
            if(speed)
            {
                g.setColour(dim.withAlpha(0.75f));g.setFont(FontOptions(10.f,Font::bold));
                g.drawText("0%",rx,ry+rh+3,40,13,Justification::centredLeft);
                g.drawText("50%",rx+rw/2-20,ry+rh+3,40,13,Justification::centred);
                g.drawText(envPlayer.envMs>0?String(int(envPlayer.envMs))+" ms":String("100%"),rx+rw-85,ry+rh+3,85,13,Justification::centredRight);
            }
        }
        centre(edit?"CHANNEL":current==3?"CONVOLUTION":current==0?"ONSET FM  /  4 VOICES"
            :current==1?"BODY FM  /  PITCH FM + AMP AM + WAVES":"THUMP SUB",264,582,485,23,ink,13);
        if(edit) return;
        if(current==3) centre(e.irPath.isEmpty()?"Drop an impulse response here":File(e.irPath).getFileName(),275,628,590,40,dim,15);
        else for(int i=0;i<2;i++)
        {
            int x=424+175*i;
            text(i?"AMP ENV":"PITCH ENV",x,608,166,19,dim,12);
            panel(x,629,166,111,dark);
            auto& s=e.strips[current];
            g.setColour(card);
            for(int j=1;j<4;j++){g.drawVerticalLine(x+j*41,630,739);g.drawHorizontalLine(630+j*27,float(x+1),float(x+165));}
            Path curve;
            for(int k=0;k<=160;k++)
            {
                float t=k/160.f;
                float value=i?std::exp(-7.f*t*1000.f/s.length):0.5f+s.sweep/96.f*jmax(0.f,1.f-t/0.55f);
                float yy=734-99*value;
                if(k==0) curve.startNewSubPath(float(x+3),yy);
                else curve.lineTo(float(x+3+k),yy);
            }
            g.setColour(Colour(0xffb0d7ec));g.strokePath(curve,PathStrokeType(1.6f));
            if(i) g.fillEllipse(x+160.f*s.length/7000,695,6,6);
            else g.fillEllipse(float(x),731-99*(0.5f+s.sweep/96.f),6,6);
        }
    }
    void mouseDown(const MouseEvent& m) override
    {
        if(m.x>=891 && m.x<1308 && m.y>=125 && m.y<169)
        {
            drag=(m.y-125)/11; e.state.getParameter(layer(drag)+"Delay")->beginChangeGesture();mouseDrag(m);
        }
        else if(m.x>=260 && m.x<876 && m.y>=bankTop && m.y<bankTop+4*bankHeight)
        {
            selected=(m.y-bankTop)/bankHeight;version=-1;
            int j=current*4+selected;
            const ScopedLock lock(e.filesLock);
            int y=(m.y-bankTop)%bankHeight;
            auto& clips=e.banks[j].clips;
            if(m.x>=273 && m.x<=581 && y>=30 && y<=91 && displayed[j]<int(clips.size()))
            {
                auto clip=clips[displayed[j]];
                int len=clip->data.getNumSamples();
                if(!len) return;
                bool fade=y<=48;
                int a=clip->first+(fade?clip->fadeIn:0);
                int b=clip->last-(fade?clip->fadeOut:0);
                double x=(m.x-278)*(len/297.0);
                if((fade || y>=74) && jmin(std::abs(x-a),std::abs(x-b))<=len*0.04)
                {
                    bool right=std::abs(x-a)>std::abs(x-b);
                    draggingClip=clip;
                    clipHandle=(fade?2:0)+(right?1:0);
                    dragOrigin=right?b:a;
                    if(m.getNumberOfClicks()>1)
                    {
                        setPoint(*clip,clipHandle,clipHandle==1?len:0);
                        draggingClip.reset();
                    }
                }
                else e.audition(clip,j);
            }
        }
        else if(!edit && current<3 && m.y>=629 && m.y<=740 && m.x>=424 && m.x<=765)
        {
            handle=m.x<595?3:4;
            gesture=e.state.getParameter(layer(current)+(handle==3?"Sweep":"Length"));
            gesture->beginChangeGesture();mouseDrag(m);
        }
    }
    void mouseDrag(const MouseEvent& m) override
    {
        if(drag>=0) e.state.getParameter(layer(drag)+"Delay")->setValueNotifyingHost(jlimit(0.f,1.f,(m.x-899)*scale/800000.f));
        if(draggingClip)
        {
            auto& c=*draggingClip;
            double step=m.mods.isShiftDown()?1.0:c.data.getNumSamples()/297.0;
            int x=dragOrigin+roundToInt(m.getDistanceFromDragStartX()*step);
            setPoint(c,clipHandle,clipHandle==2?x-c.first:clipHandle==3?c.last-x:x);
            repaint();
        }
        if(gesture)
        {
            float x=0;
            if(handle==3) x=(734-m.y)/99.f;
            if(handle==4) x=((m.x-602)*7000.f/160.f-10.f)/2990.f;
            gesture->setValueNotifyingHost(jlimit(0.f,1.f,x));
        }
    }
    void mouseUp(const MouseEvent&) override
    {
        if(draggingClip){draggingClip.reset();version=-1;}
        if(drag>=0) e.state.getParameter(layer(drag)+"Delay")->endChangeGesture();
        if(gesture){gesture->endChangeGesture();gesture=nullptr;}
        drag=-1;
    }
    bool isInterestedInFileDrag(const StringArray&) override {return true;}
    void filesDropped(const StringArray& files,int,int y) override
    {
        if(workspace==2)return;
        Array<File> list;
        for(auto& path:files)
        {
            File f(path);
            if(f.isDirectory()) list.addArray(f.findChildFiles(File::findFiles,false,"*.wav;*.aif;*.flac"));
            else list.add(f);
        }
        if(workspace==1){if(!list.isEmpty())sculptView->read(list[0]);return;}
        if(current==3 && y>=579 && !list.isEmpty()) e.setIR(list[0].getFullPathName());
        else add(current*4+(y>=bankTop && y<bankTop+4*bankHeight?(y-bankTop)/bankHeight:selected),list);
    }
};

struct Editor : AudioProcessorEditor
{
    Panel panel;
    Editor(Engine& e):AudioProcessorEditor(e),panel(e)
    {
        addAndMakeVisible(panel);
        setResizable(true,true); setResizeLimits(990,528,2880,1536);
        getConstrainer()->setFixedAspectRatio(1440.0/768);
        setSize(1350,720);
    }
    void resized() override {panel.setTransform(AffineTransform::scale(getWidth()/1440.f));}
};
AudioProcessorEditor* Engine::createEditor(){return new Editor(*this);}
