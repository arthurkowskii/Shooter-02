#include "Plugin.cpp"
#include <iostream>

static void check(bool result,const char* message)
{
    if(!result)throw std::runtime_error(message);
}

static void validate(const AudioBuffer<float>& audio)
{
    check(audio.getNumSamples()>0 && audio.getNumChannels()==2,"Empty or non-stereo render");
    for(int ch=0;ch<2;ch++)
        for(int i=0;i<audio.getNumSamples();i++)
            check(std::isfinite(audio.getSample(ch,i)),"Non-finite audio");
    check(audio.getMagnitude(0,audio.getNumSamples())>.00001f,"Silent render");
}

static void proposals(Clip& c,File folder)
{
    check(c.last>=128,"Unreadable recording");
    std::set<String> hashes;
    for(int i=0;i<6;i++)
    {
        auto r=sculpt::generate(i,3321+i);
        auto xml=sculpt::save(r).createXml()->toString();
        auto restored=sculpt::load(ValueTree::fromXml(*parseXML(xml)));
        auto a=SculptView::build(c,0,c.last,r);
        auto b=SculptView::build(c,0,c.last,restored);
        auto& audio=a->clip->data;
        validate(audio);
        check(b->clip->last==a->clip->last,"Recipe duration mismatch");
        size_t bytes=sizeof(float)*audio.getNumSamples();
        for(int ch=0;ch<2;ch++)
            check(std::memcmp(audio.getReadPointer(ch),b->clip->data.getReadPointer(ch),bytes)==0,"Non-reproducible recipe");
        hashes.insert(SHA256(audio.getReadPointer(0),bytes).toHexString());
        for(auto& stem:a->stems)check(stem.getNumSamples()==audio.getNumSamples() && stem.getNumChannels()==2,"Missing layer");
        for(int ch=0;ch<2;ch++)for(int k=0;k<audio.getNumSamples();k++)
        {
            float sum=0;
            for(auto& stem:a->stems)sum+=stem.getSample(ch,k);
            check(std::abs(sum-audio.getSample(ch,k))<.00001f,"SCULPT layers differ from mix");
        }
        if(i==0)
        {
            auto mutation=sculpt::mutate(r,0xf001ab35,true);
            auto recall=sculpt::load(ValueTree::fromXml(*sculpt::save(mutation).createXml()));
            check(recall.onset && *recall.onset==r && recall==mutation,"Mutation state lost");
            auto mutated=SculptView::build(c,0,c.last,recall);
            auto& attack=a->stems[0];auto& after=mutated->stems[0];
            float scale=after.getMagnitude(0,after.getNumSamples())/attack.getMagnitude(0,attack.getNumSamples());
            for(int k=0;k<jmin(attack.getNumSamples(),after.getNumSamples());k++)
                check(std::abs(after.getSample(0,k)-scale*attack.getSample(0,k))<.0001f,"Attack lock drift");
        }
        if(folder!=File())
        {
            auto f=folder.getNonexistentChildFile(c.file.getFileNameWithoutExtension()+" "+String(i+1)+" "+sculpt::familyNames[i],".wav");
            check(SculptView::write(f,audio,c.rate),"WAV write error");
        }
    }
    check(hashes.size()==6,"Duplicate proposals");
    std::cout<<"Six reproducible renders: "<<c.file.getFileName()<<std::endl;
}

static void trigger(Engine& engine,int frames)
{
    AudioBuffer<float> out(2,frames);
    MidiBuffer notes;notes.addEvent(MidiMessage::noteOn(1,60,1.f),3);
    engine.processBlock(out,notes);validate(out);
    check(out.getMagnitude(0,3)==0,"Early MIDI onset");
}

static void checkEnvelopes(Engine& engine,const Clip& c)
{
    auto set=[&](String id,float v){
        auto* p=engine.state.getParameter(id);check(p!=nullptr,"Missing parameter");
        p->setValueNotifyingHost(p->convertTo0to1(v));
    };
    for(int i=0;i<16;i++)
    {
        for(int k=0;k<8;k++)
        {
            set(bank(i)+"EnvL_V"+String(k),.5f);
            set(bank(i)+"EnvS_V"+String(k),2.f);
        }
        set(bank(i)+"EnvMs",10);
        set(bank(i)+"RandStart",50);
        Voice v;v.active=true;v.gain=1;
        engine.configure(v,c,i,1,1);
        check(v.pos>=c.last*.49 && v.pos<=c.last*.51,"Start randomisation failed");
        auto x=v.pos;
        float l=0,r=0;v.render(l,r);
        check(std::abs(v.pos-x-2)<.00001,"Flat speed multiplier failed");
        check(std::abs(v.levEnv.eval(.5f)-.5f)<.00001,"Level multiplier failed");
        for(int k=1;k<=480;k++)v.render(l,r);
        check(!v.active && v.age==480,"Timed envelope failed");
        set(bank(i)+"FixedSpeed",1);
        engine.configure(v,c,i,1);
        check(v.spdEnv.eval(.2f)==1.f,"Speed bypass failed");
    }
    for(int i=0;i<3;i++)
    {
        set(layer(i)+"Synth",.75f);
        set(layer(i)+"SynPitch_V0",2.f);
        if(!i)set("L0_SynVoices",4);
        engine.reset();engine.trigger(61+i,1);
        auto it=std::find_if(engine.voices.begin(),engine.voices.end(),[](auto& v){return v.active;});
        check(it!=engine.voices.end() && it->synth.kind==i && it->synth.voices==(i?1:4),"Wrong synth");
        check(std::abs(it->synth.pitchCurve.eval(0)-2)<.001f,"Pitch curve not recalled");
    }
    engine.restore(engine.defaults);
}

static void checkRack(Engine& engine)
{
    auto& rack=engine.rack;
    AudioBuffer<float> keys(4,512),input(2,512);
    keys.clear();
    Random rng(432);
    for(int k=0;k<512;k++)for(int ch=0;ch<2;ch++)input.setSample(ch,k,rng.nextFloat()*2-1);
    for(int type=1;type<fxrack::numFxTypes;type++)
    {
        rack.assign(1,0,FxRack::Type(type));
        auto id=FxRack::key(1,0);
        if(type==3 || type==6)rack.set(id+"0",.9f);
        AudioBuffer<float> output(input);
        rack.process(1,output,512,keys);
        validate(output);
        if(std::memcmp(input.getReadPointer(0),output.getReadPointer(0),512*sizeof(float))==0)
            throw std::runtime_error(std::string("FX did not process: ")+fxrack::descFor(FxRack::Type(type)).name);
        rack.set(id+"Bypass",1);
        output.makeCopyOf(input);rack.process(1,output,512,keys);
        check(std::memcmp(input.getReadPointer(0),output.getReadPointer(0),512*sizeof(float))==0,"Bypass changed signal");
    }
    rack.assign(1,0,FxRack::Type::saturation);
    rack.assign(1,1,FxRack::Type::ring);
    auto render=[&]{
        rack.reset();AudioBuffer<float> out(input);rack.process(1,out,512,keys);return out;
    };
    auto first=render();
    rack.set(FxRack::key(1,0)+"Order",1);rack.set(FxRack::key(1,1)+"Order",0);
    auto second=render();
    check(std::memcmp(first.getReadPointer(0),second.getReadPointer(0),512*sizeof(float))!=0,"Reorder ineffective");
    engine.restore(engine.snapshot());
    auto restored=render();
    check(std::memcmp(restored.getReadPointer(0),second.getReadPointer(0),512*sizeof(float))==0,"FX recall changed audio");
    engine.restore(engine.defaults);
    std::cout<<"12 inserts, bypass, reorder and recall passed"<<std::endl;
}

static void checkRouting(Engine& engine)
{
    for(int i=1;i<=4;i++)engine.getBus(false,i)->enable(true);
    check(engine.getTotalNumOutputChannels()==10,"Missing layer outputs");
    for(double rate:{44100.,48000.,96000.})
    {
        engine.prepareToPlay(rate,128);
        AudioBuffer<float> out(10,697);
        MidiBuffer notes;
        notes.addEvent(MidiMessage::noteOn(1,60,1.f),0);
        auto gain=Decibels::decibelsToGain(float(engine.master));
        float peak=0;
        for(int block=0;block<24;block++)
        {
            engine.processBlock(out,notes);
            for(int ch=0;ch<2;ch++)for(int k=0;k<out.getNumSamples();k++)
            {
                float sum=0;
                for(int i=1;i<=4;i++)sum+=out.getSample(2*i+ch,k);
                peak=jmax(peak,std::abs(sum));
                check(std::abs(out.getSample(ch,k)-sum*gain)<.00001f,"Stem sum mismatch");
            }
        }
        check(peak>.00001f,"Silent multichannel output");
    }
    for(int i=1;i<=4;i++)engine.getBus(false,i)->enable(false);
    engine.prepareToPlay(48000,64);
}

int main(int argc,char** argv)
{
    ScopedJuceInitialiser_GUI gui;
    try
    {
        auto engine=std::make_unique<Engine>();
        auto& e=*engine;
        e.prepareToPlay(48000,64);
        trigger(e,1051);
        ValueTree old("Shooter02");
        e.restore(old);
        trigger(e,128);
        checkRouting(e);
        auto factory=File::getCurrentWorkingDirectory().getChildFile("build/Factory/Presets/Field - AK47.krz");
        if(factory.existsAsFile())
        {
            auto xml=parseXML(factory);
            check(xml!=nullptr,"Unreadable factory preset");
            e.restore(ValueTree::fromXml(*xml));
            int count=0;
            for(auto& b:e.banks)for(auto& sample:b.clips)
            {
                check(sample->data.getNumSamples()>0,"Missing factory audio");++count;
            }
            check(count>0,"No samples restored");
            checkRouting(e);
            std::cout<<"Factory preset / "<<count<<" samples, stem sums at 44.1/48/96 kHz passed"<<std::endl;
            e.restore(old);
        }
        Clip c;c.rate=48000;c.last=48000;c.data.setSize(2,c.last);
        Random rng(35877);
        for(int i=0;i<c.last;i++)for(int ch=0;ch<2;ch++) c.data.setSample(ch,i,rng.nextFloat()-.5f);
        checkEnvelopes(e,c);
        checkRack(e);
        proposals(c,{});
        for(int i=1;i<argc;i++)
        {
            auto folder=File::getCurrentWorkingDirectory().getChildFile("build/SculptAuditions/Impacts");
            check(folder.createDirectory().wasOk(),"Cannot create audition folder");
            proposals(*e.decode(File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[i]))),folder);
            auto src=File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[i]));
            if(src.getFileName().containsIgnoreCase("Flamethrower"))
            {
                auto flame=e.decode(src);
                for(int j=0;j<6;j++)
                {
                    auto recipe=sculpt::generate(int(sculpt::Family::Fireball),2221+j);
                    auto shot=SculptView::build(*flame,flame->last/3,flame->last*2/3,recipe);
                    validate(shot->clip->data);
                    check(SculptView::write(folder.getNonexistentChildFile("Fireball "+String(j+1),".wav"),shot->clip->data,flame->rate),"Fireball write failed");
                }
            }
        }
        e.sculptSession=ValueTree("Sculpt");
        for(int i=0;i<6;i++)e.sculptSession.appendChild(sculpt::save(sculpt::generate(i,i+1)),nullptr);
        MemoryBlock data;e.getStateInformation(data);e.restore(old);
        e.setStateInformation(data.getData(),int(data.getSize()));
        check(e.sculptSession.getNumChildren()==6,"Session round-trip failed");
        auto panel=std::make_unique<Panel>(e);
        for(int mode:{1,2,0})
        {
            panel->switchView(mode);panel->rebuild();
            if(mode==1)
            {
                auto& view=*panel->sculptView;
                view.source=argc>1?e.decode(File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[argc-1]))):std::make_shared<Clip>(c);
                view.end=view.source->last;view.info("Ready");
                for(int i=0;i<6;i++)
                {
                    view.page.recipes[i]=sculpt::generate(i,3321+i);
                    view.results[i]=SculptView::build(*view.source,0,view.end,view.page.recipes[i]);
                }
                view.sync();
            }
            if(mode==2)
            {
                for(int i=0;i<5;i++)e.rack.assign(i,0,FxRack::Type(i+1));
                e.rack.assign(1,1,FxRack::Type::eq5);
                static_cast<FxView*>(panel->rackView.get())->select(1,1);
            }
            if(mode==0)e.restore(old);
            auto image=panel->createComponentSnapshot(panel->getLocalBounds());
            auto file=File::getCurrentWorkingDirectory().getChildFile("build/view"+String(mode)+".png");
            FileOutputStream stream(file);
            check(stream.openedOk() && stream.setPosition(0) && stream.truncate().wasOk() && PNGImageFormat().writeImageToStream(image,stream),"UI capture failed");
            if(mode==1)
            {
                auto& view=*panel->sculptView;
                TemporaryFile temp;
                auto dir=temp.getFile();
                view.send(false,dir);
                check(e.banks[4].clips.size()==1,"Bank transfer failed");
                view.send(true,dir);
                for(int i=0;i<4;i++)
                {
                    auto& b=e.banks[i*4];
                    check(b.clips.size()==1 && b.clips.front()->last>0,"Build Weapon failed");
                    check(b.clips.front()->file.getSiblingFile("Recipe.xml").existsAsFile(),"Missing recipe");
                }
                checkRouting(e);
                e.restore(old);
                check(dir.deleteRecursively(),"Could not clean test audio");
            }
        }
        std::cout<<"Audio, state and UI checks passed"<<std::endl;
        return 0;
    }
    catch(const std::exception& err){std::cerr<<err.what()<<std::endl;return 1;}
}
