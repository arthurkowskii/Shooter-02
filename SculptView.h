#pragma once
#include "SculptDsp.h"

struct SculptView : Component, private MultiTimer
{
    using Recipe=sculpt::Recipe;
    struct Take
    {
        std::shared_ptr<Clip> clip;
        std::array<AudioBuffer<float>,4> stems;
        float auditionGain=1;
    };
    struct Page
    {
        std::array<Recipe,6> recipes{};
        int selected=0;
    };
    Engine& engine;
    std::function<void()> back;
    std::function<int()> bankIndex;
    std::function<int()> clipIndex;
    std::shared_ptr<Clip> source;
    std::shared_ptr<std::optional<sculpt::Analysis>> analysis;
    std::array<std::shared_ptr<Take>,6> results;
    std::shared_ptr<Take> reference;
    Page page;
    std::vector<Page> history;
    std::vector<Recipe> favourites;
    std::array<bool,6> locked{};
    int start=0,end=0,anchor=-1,cursor=-1,compare=-1,dirty=0;
    bool advanced=false,keepAttack=false;
    String message="Drop a recording here or double-click a sample in the library";
    const Colour base{0xff242832},surface{0xff343945},dark{0xff191c23},ink{0xfff0f3f8},dim{0xffbac1ce},accent{0xffa99aff};
    OwnedArray<TextButton> controls;
    OwnedArray<Slider> knobs;
    TextButton *locks[6]{},*mode{},*attack{},*pin{},*playReference{},*fire{},*exportButton{},*sendButton{},*buildButton{};
    TextButton *openButton{},*bankButton{},*stopButton{};
    ComboBox family;
    std::unique_ptr<FileChooser> chooser;
    std::shared_ptr<std::atomic<int>> generation=std::make_shared<std::atomic<int>>(0);
    int sessionVersion;
    bool reading=false;
    ThreadPool worker{1};
    static Rectangle<int> wave(){return {20,52,1140,100};}
    static Rectangle<int> cell(int i){return {20+i%3*384,211+i/3*146,372,136};}
    TextButton* action(String text,int x,int y,int w,std::function<void()> fn)
    {
        auto b=controls.add(new TextButton(text));
        addAndMakeVisible(b);b->setBounds(x,y,w,28);b->onClick=std::move(fn);
        return b;
    }
    SculptView(Engine& e,std::function<void()> close,std::function<int()> bankFn,std::function<int()> clipFn)
        :engine(e),back(std::move(close)),bankIndex(std::move(bankFn)),clipIndex(std::move(clipFn)),sessionVersion(e.sessionVersion.load())
    {
        setOpaque(true);
        setWantsKeyboardFocus(true);
        openButton=action("OPEN",20,13,72,[this]{open();});
        bankButton=action("FROM BANK",100,13,105,[this]{
            File f;
            {const ScopedLock l(engine.filesLock);
             auto& clips=engine.banks[bankIndex()].clips;
             if(!clips.empty()) f=clips[jlimit(0,int(clips.size())-1,clipIndex())]->file;}
            if(f.existsAsFile()) read(f);else info("The selected bank is empty or offline");
        });
        action("ORIGINAL",888,13,90,[this]{
            if(source) {engine.audition(source);const ScopedLock l(engine.getCallbackLock());
                if(engine.preview==source){engine.previewVoice.pos=start;engine.previewVoice.end=end;}}
        });
        stopButton=action("STOP",986,13,65,[this]{engine.audition({});});
        action("FULL RANGE",1059,13,101,[this]{if(source) range(0,source->last);});
        addAndMakeVisible(family);family.setBounds(20,166,166,30);family.addItem("All families",1);
        for(int i=0;i<sculpt::kNumFamilies;i++) family.addItem(sculpt::familyNames[i],i+2);
        family.setSelectedId(1,dontSendNotification);
        action("GENERATE",195,167,100,[this]{generate(false);});
        action("MUTATE",302,167,88,[this]{generate(true);});
        attack=action("LOCK ATTACK",397,167,118,[this]{keepAttack=!keepAttack;sync();});
        attack->setTooltip("Keep the attack of the selected proposal when mutating");
        action("HISTORY",530,167,90,[this]{menu(false);});
        action("FAVOURITES",628,167,110,[this]{menu(true);});
        action("+ FAV",745,167,68,[this]{
            if(!source) return;
            if(favourites.size()>=48) favourites.erase(favourites.begin());
            favourites.push_back(page.recipes[page.selected]);persist();info("Saved to favourites for this source");
        });
        pin=action("SET A",825,167,74,[this]{if(results[page.selected]){compare=page.selected;reference=results[compare];sync();}});
        playReference=action("PLAY A",906,167,78,[this]{audition(reference);});
        mode=action("ADVANCED",1000,167,160,[this]{advanced=!advanced;sync();});
        for(int i=0;i<6;i++)
        {
            auto r=cell(i);
            locks[i]=action("LOCK",r.getRight()-70,r.getY()+9,58,[this,i]{locked[i]=!locked[i];sync();persist();});
            locks[i]->setTooltip("Keep proposal "+String(i+1)+" through Generate and Mutate");
        }
        for(int i=0;i<6+int(std::size(sculpt::detailNames));i++)
        {
            auto s=knobs.add(new Slider(Slider::RotaryHorizontalVerticalDrag,Slider::NoTextBox));
            addAndMakeVisible(s);s->setRange(0,100,0.1);
            s->setColour(Slider::rotarySliderFillColourId,i<6?accent:accents[0]);
            if(i<6) s->setBounds(60+i*192,537,100,91);
            else
            {
                int j=i-6,columns=(int(std::size(sculpt::detailNames))+1)/2;
                int width=1140/columns;
                s->setBounds(20+(j%columns)*width,235+(j/columns)*132,width,92);
            }
            s->onValueChange=[this,i,s]{
                if(!source)return;
                auto& r=page.recipes[page.selected];
                (i<6?r.macro[i]:r.detail[i-6])=float(s->getValue()/100);
                dirty|=1<<page.selected;results[page.selected].reset();
                ++*generation;startTimer(1,95);persist();enableActions();repaint();
            };
        }
        fire=action("FIRE",20,664,96,[]{});
        fire->setColour(TextButton::buttonColourId,Colour(0xffd53121));
        fire->setTooltip("Hold to repeat at the Shooter fire rate");
        fire->onStateChange=[this]{
            if(fire->isDown() && !isTimerRunning(2)){play(page.selected);startTimer(2,roundToInt(60000.f/float(engine.rpm)));}
            if(!fire->isDown())stopTimer(2);
        };
        exportButton=action("RENDER WAV",697,664,128,[this]{exportWav();});
        sendButton=action("SEND TO BANK",834,664,142,[this]{send(false);});
        buildButton=action("BUILD WEAPON",985,664,175,[this]{
            if(!results[page.selected])return;
            PopupMenu m;m.addItem(1,"Replace the current patch with four editable layers");
            m.showMenuAsync({},[safe=SafePointer<SculptView>(this)](int id){if(id && safe)safe->send(true);});
        });
        sync();
    }
    ~SculptView() override {++*generation;worker.removeAllJobs(true,-1);}
    void info(String s){message=s;repaint();}
    void enableActions()
    {
        for(auto b:{fire,exportButton,sendButton,buildButton,pin})b->setEnabled(!reading && results[page.selected]!=nullptr);
        playReference->setEnabled(!reading && reference!=nullptr);
    }
    void sync()
    {
        for(auto b:controls)b->setEnabled((source!=nullptr && !reading) || b==openButton || b==bankButton || b==stopButton);
        enableActions();
        for(int i=0;i<6;i++)
        {
            locks[i]->setVisible(!advanced);
            locks[i]->setButtonText(locked[i]?"FIXED":"LOCK");
            locks[i]->setColour(TextButton::buttonColourId,locked[i]?accent.darker():surface.brighter(.12f));
        }
        pin->setButtonText(compare<0?"SET A":"A : "+String(compare+1));
        mode->setButtonText(advanced?"PROPOSALS":"ADVANCED");
        attack->setColour(TextButton::buttonColourId,keepAttack?accent.darker():surface.brighter(.12f));
        auto& r=page.recipes[page.selected];
        for(int i=0;i<knobs.size();i++)
        {
            knobs[i]->setVisible(i<6 || advanced);
            knobs[i]->setEnabled(source!=nullptr && !reading);
            if(source) knobs[i]->setValue(100*(i<6?r.macro[i]:r.detail[i-6]),dontSendNotification);
        }
        repaint();
    }
    void persist()
    {
        if(!source || reading)return;
        ValueTree v("Sculpt");
        v.setProperty("source",source->file.getFullPathName(),nullptr);
        v.setProperty("start",start,nullptr);v.setProperty("end",end,nullptr);
        v.setProperty("selected",page.selected,nullptr);
        for(int i=0;i<6;i++)
        {
            auto t=sculpt::save(page.recipes[i]);t.setProperty("locked",locked[i],nullptr);v.appendChild(t,nullptr);
        }
        for(auto& r:favourites) v.appendChild(sculpt::save(r),nullptr);
        const ScopedLock l(engine.filesLock);
        if(engine.sessionVersion==sessionVersion)engine.sculptSession=v;
    }
    void reopen()
    {
        ValueTree v;
        {const ScopedLock l(engine.filesLock);v=engine.sculptSession;}
        if(v.getNumChildren()>=6 && File::isAbsolutePath(v["source"].toString())) read(File(v["source"].toString()),v);
    }
    void open()
    {
        chooser=std::make_unique<FileChooser>("Choose a recording",File(),"*.wav;*.aif;*.aiff;*.flac");
        chooser->launchAsync(FileBrowserComponent::openMode|FileBrowserComponent::canSelectFiles,
            [safe=SafePointer<SculptView>(this)](const FileChooser& c){if(safe && c.getResult().existsAsFile())safe->read(c.getResult());});
    }
    void read(File file,ValueTree saved={})
    {
        if(!saved.isValid() && file.getParentDirectory().isAChildOf(library().getSiblingFile("Sculpt")))
            if(auto xml=parseXML(file.getSiblingFile("Recipe.xml")))
            {
                auto t=ValueTree::fromXml(*xml);
                if(t.hasType("Sculpt") && t.getNumChildren()>=6 && File::isAbsolutePath(t["source"].toString()) && File(t["source"].toString()).existsAsFile())
                {file=File(t["source"].toString());saved=t;}
            }
        stopTimer(1);stopTimer(2);engine.audition({});
        reading=true;sync();
        auto token=generation;int id=++*token;
        info("Reading "+file.getFileName());
        worker.addJob([safe=SafePointer<SculptView>(this),token,id,file,saved,e=&engine]{
            if(*token!=id)return;
            auto c=e->decode(file);
            MessageManager::callAsync([safe,token,id,c,saved]{
                if(!safe || *token!=id)return;
                safe->reading=false;safe->sync();
                if(c->last<128 || c->rate<8000 || c->rate>384000 || c->data.getMagnitude(0,c->last)<1.e-7f)
                {safe->info("Unsupported, silent or missing source");if(safe->source)safe->schedule();return;}
                safe->source=c;safe->range(0,c->last,saved);
            });
        });
    }
    void range(int a,int b,ValueTree saved={})
    {
        start=jlimit(0,source->last-128,int(saved.getProperty("start",a)));
        end=jlimit(start+128,source->last,int(saved.getProperty("end",b)));
        page.selected=jlimit(0,5,int(saved["selected"]));compare=-1;reference.reset();
        history.clear();favourites.clear();results={};locked={};anchor=cursor=-1;
        analysis=std::make_shared<std::optional<sculpt::Analysis>>();
        for(int i=0;i<6;i++)
        {
            auto t=saved.getChild(i);
            page.recipes[i]=t.isValid()?sculpt::load(t):fresh(i);
            locked[i]=bool(t["locked"]);
        }
        for(int i=6;i<jmin(54,saved.getNumChildren());i++) favourites.push_back(sculpt::load(saved.getChild(i)));
        schedule();
    }
    Recipe fresh(int i)
    {
        int f=family.getSelectedId()-2;
        return sculpt::generate(f<0?i:f,uint32_t(Random::getSystemRandom().nextInt()));
    }
    void remember()
    {
        if(history.size()>=32) history.erase(history.begin());
        history.push_back(page);
    }
    void generate(bool mutation)
    {
        if(!source)return;
        remember();
        auto parent=page.recipes[page.selected];
        for(int i=0;i<6;i++)if(!locked[i])
        {
            page.recipes[i]=mutation?sculpt::mutate(parent,uint32_t(Random::getSystemRandom().nextInt()),keepAttack):fresh(i);
            results[i].reset();
        }
        advanced=false;schedule();
    }
    void menu(bool fav)
    {
        PopupMenu m;
        int count=int(fav?favourites.size():history.size());
        if(!count){info(fav?"Use + FAV to save a proposal":"Generate or mutate to start a history");return;}
        for(int i=count-1;i>=0;i--)
        {
            auto& r=fav?favourites[i]:history[i].recipes[history[i].selected];
            m.addItem(i+1,String(i+1)+"   "+String(sculpt::familyNames[r.family]));
        }
        m.showMenuAsync({},[safe=SafePointer<SculptView>(this),fav](int id){
            if(!safe || id<=0)return;
            if(fav && id<=int(safe->favourites.size()))
            {
                safe->remember();int i=safe->page.selected;
                safe->page.recipes[i]=safe->favourites[id-1];safe->results[i].reset();
            }
            else if(!fav && id<=int(safe->history.size()))
            {
                auto previous=safe->history[id-1];safe->remember();safe->page=previous;safe->results={};
            }
            else return;
            safe->schedule();
        });
    }
    void timerCallback(int id) override
    {
        if(id==1)schedule();
        else if(isShowing())play(page.selected);
        else stopTimer(2);
    }
    static std::shared_ptr<Take> build(Clip& c,int a,int b,const Recipe& r,std::optional<sculpt::Analysis>* cache=nullptr)
    {
        AudioBuffer<float> input(c.data.getArrayOfWritePointers(),c.data.getNumChannels(),a,b-a);
        if(cache && !cache->has_value())*cache=sculpt::analyze(input,c.rate);
        auto audio=sculpt::render(input,c.rate,r,cache?&cache->value():nullptr);
        auto t=std::make_shared<Take>();
        t->stems=std::move(audio.layers);
        auto& p=t->clip;p=std::make_shared<Clip>();
        p->rate=c.rate;p->data=std::move(audio.mix);p->last=p->data.getNumSamples();
        float rms=0;
        for(int i=0;i<p->last;i+=1024)rms=jmax(rms,p->data.getRMSLevel(0,i,jmin(1024,p->last-i)));
        t->auditionGain=jmin(4.f,.15f/jmax(.001f,rms),.49f/jmax(.001f,p->data.getMagnitude(0,p->last)));
        for(int i=0;i<4096;i++)
        {
            int x=int(i*double(p->last)/4096),y=int((i+1)*double(p->last)/4096);
            p->peaks[i]=p->data.getMagnitude(x,y-x);
        }
        return t;
    }
    void schedule()
    {
        stopTimer(1);persist();sync();dirty=0;
        for(int i=0;i<6;i++)if(!results[i])dirty|=1<<i;
        auto token=generation;int id=++*token;
        info(dirty?"Rendering proposals...":"Ready");
        for(int n=0;n<6;n++)
        {
            int i=(n+page.selected)%6;
            if(dirty&(1<<i))worker.addJob([safe=SafePointer<SculptView>(this),token,id,i,c=source,a=start,b=end,r=page.recipes[i],cache=analysis]{
                if(*token!=id)return;
                auto t=build(*c,a,b,r,cache.get());
                MessageManager::callAsync([safe,token,id,i,t]{
                    if(!safe || *token!=id)return;
                    safe->results[i]=t;safe->dirty&=~(1<<i);
                    if(!safe->dirty)safe->info("Ready");
                    safe->enableActions();safe->repaint();
                });
            });
        }
    }
    void play(int i){audition(results[i]);}
    void audition(const std::shared_ptr<Take>& t)
    {
        if(t)
        {
            engine.audition(t->clip);
            const ScopedLock l(engine.getCallbackLock());
            if(engine.preview==t->clip)engine.previewVoice.gain=t->auditionGain;
        }
    }
    static bool write(const File& file,const AudioBuffer<float>& audio,double rate)
    {
        TemporaryFile tmp(file);
        std::unique_ptr<OutputStream> out=tmp.getFile().createOutputStream();
        if(!out)return false;
        auto options=AudioFormatWriterOptions().withSampleRate(rate).withBitsPerSample(32).withNumChannels(audio.getNumChannels());
        auto writer=WavAudioFormat().createWriterFor(out,options);
        if(!writer || !writer->writeFromAudioSampleBuffer(audio,0,audio.getNumSamples()) || !writer->flush()) return false;
        writer.reset();return tmp.overwriteTargetFileWithTemporary();
    }
    void exportWav()
    {
        auto t=results[page.selected];if(!t)return;
        chooser=std::make_unique<FileChooser>("Render proposal",File::getSpecialLocation(File::userDocumentsDirectory).getChildFile("Sculpt.wav"),"*.wav");
        chooser->launchAsync(FileBrowserComponent::saveMode|FileBrowserComponent::warnAboutOverwriting,
            [safe=SafePointer<SculptView>(this),t](const FileChooser& c){
                if(!safe || c.getResult()==File())return;
                auto f=c.getResult().withFileExtension("wav");
                if((safe->source && f==safe->source->file) || (f!=c.getResult() && f.existsAsFile())){safe->info("Choose a new WAV name");return;}
                safe->info(write(f,t->clip->data,t->clip->rate)?"WAV saved":"Could not write WAV");
            });
    }
    void send(bool all,File root=library().getSiblingFile("Sculpt"))
    {
        auto t=results[page.selected];if(!t)return;
        int index=bankIndex();
        persist();
        auto patch=engine.defaults.createCopy();
        auto dir=root.getChildFile(Uuid().toString());
        ValueTree session;
        {
            const ScopedLock l(engine.filesLock);
            if(!all && engine.banks[index].clips.size()>=5){info("Bank full - select another bank in Shooter");return;}
            session=engine.sculptSession.createCopy();
        }
        if(!session.isValid() || !dir.createDirectory() || !session.createXml()->writeTo(dir.getChildFile("Recipe.xml"))){info("Cannot save recipe");return;}
        for(int i=0;i<(all?4:1);i++)
        {
            auto file=dir.getChildFile((all?names[i]:String("Impact"))+".wav");
            if(!write(file,all?t->stems[i]:t->clip->data,t->clip->rate)){info("Could not save layers");return;}
            if(all)patch.setProperty(bank(i*4),file.getFullPathName(),nullptr);
            else
            {
                auto c=engine.decode(file);
                if(!c->last){info("Cannot load rendered sample");return;}
                const ScopedLock l(engine.filesLock);
                if(engine.sessionVersion!=sessionVersion || engine.banks[index].clips.size()>=5){info("Destination changed");return;}
                Bank b;b.clips=engine.banks[index].clips;
                b.clips.push_back(c);engine.replace(index,std::move(b));
            }
        }
        if(all)
        {
            patch.setProperty("title","Sculpt - "+source->file.getFileNameWithoutExtension(),nullptr);
            patch.appendChild(session,nullptr);
            patch.getChildWithProperty("id",layer(2)+"Synth").setProperty("value",0,nullptr);
            engine.restore(patch);
            sessionVersion=engine.sessionVersion;
        }
        back();
    }
    static void drawAudio(Graphics& g,Rectangle<int> r,const Clip& c,Colour colour)
    {
        g.setColour(colour);
        for(int i=0;i<r.getWidth();i++)
        {
            float peak=0;
            for(int j=i*4096/r.getWidth();j<(i+1)*4096/r.getWidth();j++)peak=jmax(peak,c.peaks[j]);
            float h=jlimit(.5f,r.getHeight()*.5f,peak*r.getHeight()*.5f);
            g.drawVerticalLine(r.getX()+i,r.getCentreY()-h,r.getCentreY()+h);
        }
    }
    void paint(Graphics& g) override
    {
        g.fillAll(base);
        auto text=[&](String s,Rectangle<int> r,Colour c,float size){
            g.setColour(c);g.setFont(FontOptions(size,Font::bold));g.drawText(s,r,Justification::centred);
        };
        g.setColour(dark);g.fillRect(wave());
        if(source)
        {
            text(source->file.getFileName()+"     /     "+String(1000.*(end-start)/source->rate,1)+" ms",{212,13,664,28},ink,15);
            drawAudio(g,wave(),*source,dim);
            g.setColour(accent.withAlpha(.22f));
            int a=cursor>=0?jmin(cursor,anchor):start,b=cursor>=0?jmax(cursor,anchor):end;
            g.fillRect(20+int(1140.*a/source->last),52,int(1140.*(b-a)/source->last),100);
        }
        else text("DROP A RECORDING   /   WAV   AIFF   FLAC",wave(),dim,19);
        if(!advanced)for(int i=0;i<6;i++)
        {
            auto r=cell(i);auto c=page.selected==i?accent:dim;
            g.setColour(surface);g.fillRoundedRectangle(r.toFloat(),4);
            if(page.selected==i){g.setColour(c);g.drawRoundedRectangle(r.toFloat(),4,2);}
            text("0"+String(i+1),{r.getX()+8,r.getY()+9,34,28},c,14);
            if(!source)continue;
            text(sculpt::familyNames[page.recipes[i].family],{r.getX()+48,r.getY()+9,220,28},ink,16);
            if(auto t=results[i])
            {
                drawAudio(g,{r.getX()+14,r.getY()+44,344,60},*t->clip,c);
                text("PLAY     /     "+String(roundToInt(t->clip->last*1000./t->clip->rate))+" ms",{r.getX(),r.getBottom()-30,r.getWidth(),24},dim,12);
            }
            else text("...",r,dim,18);
        }
        g.setColour(surface);g.fillRect(0,513,getWidth(),136);
        for(int i=0;i<knobs.size();i++)if(knobs[i]->isVisible())
        {
            auto r=knobs[i]->getBounds();
            text(String(i<6?sculpt::macroNames[i]:sculpt::detailNames[i-6]).toUpperCase(),{r.getX(),r.getY()-19,r.getWidth(),22},ink,13);
        }
        text(message,{126,662,557,32},dim,14);
        text("DESTINATION   /   "+names[bankIndex()/4].toUpperCase()+"   /   BANK "+String(bankIndex()%4+1),{690,698,476,24},dim,12);
    }
    int position(int x) const {return roundToInt(jlimit(0.,1.,(x-20)/1140.)*source->last);}
    bool keyPressed(const KeyPress& key) override
    {
        if(!source || reading)return false;
        int i=int(key.getTextCharacter())-'1';
        if(isPositiveAndBelow(i,6)){page.selected=i;sync();persist();play(i);return true;}
        if(key==KeyPress::spaceKey){play(page.selected);return true;}
        if(key==KeyPress::escapeKey){engine.audition({});return true;}
        return false;
    }
    void mouseDown(const MouseEvent& m) override
    {
        if(!source || reading)return;
        grabKeyboardFocus();
        if(wave().contains(m.getPosition()))anchor=position(m.x);
        if(!advanced)for(int i=0;i<6;i++)if(cell(i).contains(m.getPosition()))
        {page.selected=i;sync();persist();play(i);}
    }
    void mouseDrag(const MouseEvent& m) override
    {
        if(anchor<0 || !source)return;
        int p=position(m.x);
        cursor=std::abs(p-anchor)>=128?p:-1;repaint();
    }
    void mouseUp(const MouseEvent&) override
    {
        if(anchor>=0 && cursor>=0 && source)range(jmin(cursor,anchor),jmax(cursor,anchor));
        anchor=cursor=-1;
    }
};
