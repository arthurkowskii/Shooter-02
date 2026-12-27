#pragma once

struct FxView : Component, private Timer
{
    using Type=FxRack::Type;
    FxRack& rack;
    int lane=1,slot=0,drag=-1;
    Type displayed=Type::none;
    const Colour base{0xff292d36},card{0xff363b47},dark{0xff191c23},ink{0xffedf0f6},dim{0xffb4bbca};
    OwnedArray<TextButton> buttons;
    OwnedArray<Slider> params;
    OwnedArray<State::SliderAttachment> attachments;
    std::unique_ptr<FileChooser> chooser;
    ValueTree copied;
    String status;
    Colour colour(int i) const{return i==4?ink:accents[i];}
    String title(int i) const{return i==4?String("MASTER"):names[i].toUpperCase();}
    Rectangle<int> cell(int i,int j) const{return {15+284*i,98+42*j,274,37};}
    FxView(FxRack& r):rack(r)
    {
        setOpaque(true);
        auto action=[&](String label,int x,int w,std::function<void()> fn){
            auto b=buttons.add(new TextButton(label));
            addAndMakeVisible(b);b->setBounds(x,12,w,30);b->onClick=std::move(fn);
        };
        action("COPY CHAIN",779,110,[this]{copied=snapshot();status="Copied "+title(lane);});
        action("PASTE",896,78,[this]{restore(copied);});
        action("SAVE",982,74,[this]{choose(true);});
        action("LOAD",1064,74,[this]{choose(false);});
        action("DUPLICATE FX",1150,134,[this]{
            for(int j:rack.order(lane))if(rack.slot[lane][j].effect()==Type::none)
            {
                if(displayed==Type::none)return;
                auto s=snapshot();apply(s.getChild(slot),j,false);select(lane,j);return;
            }
            status="Chain full";
        });
        action("REMOVE FX",1293,132,[this]{rack.assign(lane,slot,Type::none);select(lane,slot);});
        select(1,0);startTimerHz(15);
    }
    ValueTree snapshot() const
    {
        ValueTree chain("ShooterFX");
        for(auto& s:rack.slot[lane])
        {
            ValueTree t("Insert");
            t.setProperty("type",int(s.effect()),nullptr);t.setProperty("position",int(s.position->load()),nullptr);
            t.setProperty("bypass",s.bypass->load(),nullptr);
            for(int k=0;k<10;k++)t.setProperty("p"+String(k),s.value[k]->load(),nullptr);
            chain.appendChild(t,nullptr);
        }
        return chain;
    }
    void apply(ValueTree t,int j,bool position)
    {
        auto id=FxRack::key(lane,j);
        rack.set(id+"Bypass",1);
        for(int k=0;k<10;k++)rack.set(id+String(k),jlimit(0.f,1.f,float(t["p"+String(k)])));
        if(position)rack.set(id+"Order",int(t["position"]));
        rack.set(id+"Type",int(t["type"]));rack.set(id+"Bypass",float(t["bypass"]));
    }
    void restore(ValueTree chain)
    {
        if(!chain.hasType("ShooterFX") || chain.getNumChildren()!=8){status="No valid chain";return;}
        int mask=0;
        for(auto t:chain)
        {
            if(!t.hasType("Insert") || !isPositiveAndBelow(int(t["type"]),fxrack::numFxTypes)
               || !isPositiveAndBelow(int(t["position"]),8)){status="Invalid chain";return;}
            mask|=1<<int(t["position"]);
        }
        if(mask!=255){status="Invalid order";return;}
        for(int j=0;j<8;j++)apply(chain.getChild(j),j,true);
        select(lane,rack.order(lane)[0]);status="Loaded "+title(lane);
    }
    void choose(bool save)
    {
        auto dir=library().getSiblingFile("FX");
        if(!dir.createDirectory()){status="Cannot open FX folder";return;}
        chooser=std::make_unique<FileChooser>(save?"Save FX chain":"Load FX chain",dir,"*.sfxchain");
        auto flags=save?FileBrowserComponent::saveMode|FileBrowserComponent::warnAboutOverwriting:FileBrowserComponent::openMode|FileBrowserComponent::canSelectFiles;
        chooser->launchAsync(flags,[safe=SafePointer<FxView>(this),save](const FileChooser& c){
            auto f=c.getResult();if(!safe || f==File())return;
            if(save)
            {
                auto target=f.withFileExtension("sfxchain");
                if(f!=target && target.existsAsFile()){safe->status="Name already in use";return;}
                safe->status=safe->snapshot().createXml()->writeTo(target)?"Chain saved":"Save failed";
            }
            else if(auto xml=parseXML(f))safe->restore(ValueTree::fromXml(*xml));
            else safe->status="Could not read chain";
        });
    }
    void select(int i,int j)
    {
        lane=i;slot=j;status.clear();
        displayed=rack.slot[i][j].effect();
        attachments.clear();params.clear();
        auto& d=fxrack::descFor(displayed);
        for(int k=0;k<d.numParams;k++)
        {
            auto s=params.add(new Slider(Slider::RotaryHorizontalVerticalDrag,Slider::NoTextBox));
            addAndMakeVisible(s);
            s->setBounds(23+k*140,537,126,126);
            s->setColour(Slider::rotarySliderFillColourId,colour(i));
            auto id=FxRack::key(i,j)+String(k);
            attachments.add(new State::SliderAttachment(*rack.state,id,*s));
            s->setDoubleClickReturnValue(true,fxrack::defaultNormalized(displayed,k));
            s->textFromValueFunction=[type=displayed,k](double v){return fxrack::formatParamValue(type,k,float(v));};
            s->setTooltip(rack.state->getParameter(id)->getName(80));
        }
        repaint();
    }
    void menu()
    {
        PopupMenu m;
        for(int i=1;i<fxrack::numFxTypes;i++)m.addItem(i,fxrack::descFor(Type(i)).name,true,Type(i)==displayed);
        m.showMenuAsync({},[safe=SafePointer<FxView>(this),i=lane,j=slot](int id){
            if(!safe || !id)return;
            safe->rack.assign(i,j,Type(id));safe->select(i,j);
        });
    }
    void mouseDown(const MouseEvent& e) override
    {
        drag=-1;
        for(int i=0;i<5;i++)
        {
            auto order=rack.order(i);
            if(Rectangle<int>(15+i*284,54,274,39).contains(e.getPosition()))select(i,order[0]);
            for(int j=0;j<8;j++)
            {
                auto r=cell(i,j);if(!r.contains(e.getPosition()))continue;
                select(i,order[j]);
                if(displayed==Type::none || e.x>=r.getRight()-34 || e.mods.isPopupMenu())menu();
                else if(e.x<r.getX()+42)
                {
                    auto& s=rack.slot[i][slot];rack.set(FxRack::key(i,slot)+"Bypass",s.bypass->load()>.5f?0:1);
                }
                else drag=j;
                return;
            }
        }
    }
    void mouseDrag(const MouseEvent& e) override
    {
        if(drag<0)return;
        int dest=jlimit(0,7,(e.y-98)/42);
        if(dest==drag)return;
        auto order=rack.order(lane);
        for(int j=drag;j!=dest;)
        {
            int next=j+(j<dest?1:-1);std::swap(order[j],order[next]);j=next;
        }
        for(int j=0;j<8;j++)rack.set(FxRack::key(lane,order[j])+"Order",float(j));
        drag=dest;repaint();
    }
    void mouseUp(const MouseEvent&) override{drag=-1;}
    void timerCallback() override
    {
        if(!isShowing())return;
        if(rack.slot[lane][slot].effect()!=displayed)select(lane,slot);
        repaint();
    }
    void paint(Graphics& g) override
    {
        g.fillAll(base);
        auto text=[&](String s,Rectangle<int> r,Colour c,float size){
            g.setColour(c);g.setFont(FontOptions(size,Font::bold));g.drawText(s,r,Justification::centred);
        };
        text("INSERTS",{14,11,104,30},ink,18);
        text(status.isEmpty()?"Click + to add   /   Drag to reorder   /   ON to bypass   /   ... to replace":status,{124,11,558,30},dim,14);
        for(int i=0;i<5;i++)
        {
            auto order=rack.order(i);
            g.setColour(colour(i));g.fillRect(15+i*284,54,274,37);
            text(title(i),{15+i*284,54,274,37},dark,16);
            for(int j=0;j<8;j++)
            {
                auto r=cell(i,j);
                auto& s=rack.slot[i][order[j]];
                bool selected=lane==i && slot==order[j],bypassed=s.bypass->load()>.5f;
                auto type=s.effect();
                g.setColour(selected?colour(i).withAlpha(.22f):type==Type::none?dark:card);
                g.fillRoundedRectangle(r.toFloat(),3);
                if(selected){g.setColour(colour(i));g.drawRoundedRectangle(r.toFloat(),3,1.5f);}
                if(type==Type::none)text("+",r,dim,18);
                else
                {
                    text(bypassed?"BYP":"ON",r.removeFromLeft(42),bypassed?dim:colour(i),12);
                    text("...",r.removeFromRight(34),ink,16);
                    text(fxrack::descFor(type).name,r,bypassed?dim:ink,15);
                }
            }
        }
        g.setColour(dark);g.fillRect(0,447,1440,283);
        const auto& d=fxrack::descFor(displayed);
        text(title(lane)+"    /    "+String(d.name).toUpperCase(),{20,459,1400,36},colour(lane),20);
        text(d.description,{20,495,1400,28},dim,15);
        for(int k=0;k<params.size();k++)text(d.params[k].label,{16+k*140,670,140,26},ink,13);
        if(displayed==Type::none)text("SELECT AN INSERT ABOVE",{20,566,1400,40},dim,16);
    }
};

inline std::unique_ptr<Component> FxRack::editor(){return std::make_unique<FxView>(*this);}
