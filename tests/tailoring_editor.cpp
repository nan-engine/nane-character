#include "studio_tailoring.hpp"
#include "studio_widgets.hpp"
#include "character_wardrobe.hpp"

#include <glm/glm.hpp>
#include <iostream>
#include <stdexcept>

namespace nane {
using namespace tailoring;

// Feed the actual ImGui controls in a private context, without an SDL window
// or desktop mouse. The blank panel starts flat in front of the test surface.
struct TailoringEditorTest {
    using Tool=StudioTailoring::Tool;
    StudioTailoring room;
    ImGuiIO& io=ImGui::GetIO();
    void expect(bool condition,const char* message) const {
        if (!condition) throw std::runtime_error(std::string(message)+" "+room.error);
    }
    void frame(V2 mouse,bool down=false) {
        io.AddMousePosEvent(mouse.x,mouse.y);
        if (io.MouseDown[0]!=down) io.AddMouseButtonEvent(0,down);
        ImGui::NewFrame();
        const auto result=room.draw(1.f/90.f);
        ImGui::Render();
        expect(result==StudioTailoring::Result::editing,"Premature exit");
    }
    void run() {
        io.DisplaySize={1440,960};
        io.DeltaTime=1.f/90.f;
        io.IniFilename=nullptr;
        io.BackendFlags|=ImGuiBackendFlags_RendererHasVtxOffset;
        unsigned char* tex=nullptr;
        int w=0,h=0;
        io.Fonts->GetTexDataAsRGBA32(&tex,&w,&h);
        studio::apply_theme();
        Body form;
        form.bones=50;form.height=1.78f;form.shoulders=1.40f;form.hips=.91f;form.half_shoulder=.18f;
        CookedSkinVertex skin{};skin.weights[0]=1;
        for (V3 v:{V3{-.5f,0,0},V3{.5f,0,0},V3{.5f,1.78f,0},V3{-.5f,1.78f,0}})
            form.vertices.push_back({v,{0,0,1},skin});
        form.faces={{0,1,2},{0,2,3}};
        room.sim.set_body(std::move(form));
        room.start(draft(room.sim.body(),5));
        room.angle_=room.pitch_=0;
        room.play=false;
        room.view_=2;
        frame({-1,-1});frame({-1,-1});
        const auto base=room.sim.sheet();
        const auto top=room.fabric_[0].p;
        const float scale=(room.fabric_[1].p.x-top.x)/(base.points[1].local.x-base.points[0].local.x);
        expect(scale>100,"Missing projection");
        const auto at=[&](float x,float y){return top+scale*V2(x+.2f,-y);};
        const auto drag=[&](V2 start,V2 end) {
            frame(start);frame(start,true);frame(end,true);frame(end,true);frame(end);
        };
        room.tool_=Tool::cutout;
        drag(at(-.06f,-.12f),at(.06f,-.21f));
        expect(room.pattern.panels[0].rings.size()==2,"3D cutout");
        for (const auto& p:room.sim.sheet().positions)
            expect(std::abs(p.z-base.positions[0].z)<.0001f,"A cut reset the drape");
        room.history(true);
        expect(room.sim.sheet().positions==base.positions,"Undo changed the fit");
        room.history(false);
        expect(room.pattern.panels[0].rings.size()==2,"Redo lost the cut");
        room.history(true);
        room.tool_=Tool::slit;
        drag(at(.107f,-.431f),at(.11f,-.28f));
        expect(room.pattern.panels[0].rings[0].size()==7,"3D slit");
        room.history(true);
        room.tool_=Tool::move;
        drag(at(.01f,-.24f),at(.074f,-.17f));
        expect(room.sim.sheet().positions!=base.positions && !room.held_,"3D pull or release");
        room.history(true);
        room.pin_mode_=true;
        const auto middle=at(0,-.2f);
        frame(middle);frame(middle,true);frame(middle);
        expect(room.pattern.pins.size()==3,"Attach pin");
        room.history(true);
        room.view_=1;
        room.tool_=Tool::insert;
        frame({-1,-1});frame({-1,-1});
        const auto origin=room.layout_[0].offset;
        frame(origin);frame(origin,true);frame(origin);
        expect(room.pattern.panels[0].rings.front().size()==5,"2D insert");
        expect(!room.finish(StudioTailoring::Result::bake).empty(),"Bake");
        std::cout<<"ImGui 2D edit, 3D cutout, slit, pull, pin, undo, redo and bake OK"<<std::endl;
        auto pkg=make_default_character_package("pose-test","Pose test");
        room.init(mannequin(pkg),{});
        room.start(draft(room.sim.body(),8));
        room.play=false;
        for (int i=0;i<8;++i) room.advance();
        const auto original=room.sim.sheet().positions;
        const auto old_weights=room.weights();
        room.test_pose(2,1,false,true,1);
        frame({-1,-1});
        const auto hovered=room.fabric_[2].p;
        room.strength_=0;
        frame(hovered);frame(hovered,true);frame(hovered);
        expect(!room.stroke_ && !room.manual(),"Zero strength left a pending stroke");
        room.strength_=.44f;
        frame(hovered);frame(hovered,true);frame(hovered);
        expect(room.manual() && room.sampled_.has_value(),"Stroke not committed");
        const auto sample=*room.sampled_;
        expect(room.weights()!=old_weights && room.sim.sheet().positions==original,"Painting changed the fitting");
        const auto changed=room.weights();
        room.history(true);
        expect(!room.manual() && room.weights()==old_weights,"Weight undo");
        room.history(false);
        expect(room.manual() && room.weights()==changed,"Weight redo");
        const auto& points=room.sim.sheet().points;
        Id copy=0;
        while (copy<points.size() && points[copy].weld==copy) ++copy;
        expect(copy<points.size(),"No sleeve seam");
        room.paint(copy,8,0,0,1,.317f);
        for (Id i=0;i<points.size();++i) {
            if (points[i].weld==points[copy].weld)
                expect(std::abs(influence(room.weights()[i],8)-.317f)<1.e-5f,"Point edit split a seam");
            else expect(room.weights()[i]==changed[i],"Point edit spread beyond the selected vertex");
        }
        room.history(true);
        expect(room.weights()==changed,"Point edit undo");
        room.test_pose(2,.7f,true,true,8);
        room.advance();
        expect(room.active().steps()==1 && room.active().sheet().positions!=original,"Missing preview drape");
        const auto settled=room.active().shell().positions;
        room.capture_drape();
        expect(room.corrected() && room.samples().size()==1 && room.active().steps()==0,
               "Capturing did not return to the baked preview");
        for (Id i=0;i<settled.size();++i)
            expect(glm::length(settled[i]-room.active().shell().positions[i])<.00001f,
                   "The captured exterior, lining or rim changed");
        room.history(true);
        expect(room.samples().empty(),"Undo did not remove the capture");
        room.history(false);
        expect(room.corrected() && room.samples().size()==1,"Redo lost the capture");
        room.samples_[1]=room.samples();
        auto independent=std::make_shared<DrapeSample>(*room.samples().front());
        independent->label="different take";
        room.samples_[1].push_back(independent);
        room.remove_drape(0,false);
        expect(room.samples().empty() && room.samples_[1].size()==2,"Local removal lost a lower layer");
        room.history(true);
        room.remove_drape(0);
        expect(room.samples().empty() && room.samples_[1].size()==1 && room.samples_[1].front()==independent,
               "Removing a capture set lost an independent key");
        room.history(true);
        expect(room.samples_[1].size()==2,"Undo lost a supporting capture");
        auto item=room.finish(StudioTailoring::Result::bake).front();
        expect(item.sheet.positions==original && item.hand_weights && item.skin==changed,"Baked the posed mesh");
        room.start(item.pattern,&item);
        expect(!room.testing() && room.weights()==changed && room.samples().size()==1,
               "Reopening lost animation weights or a capture");
        auto edited=room.pattern;
        edited.panels[0].rings[0][4].x+=.005f;
        room.recut(edited);
        expect(room.samples().empty(),"A recut kept incompatible poses");
        expect(room.manual() && room.weights().size()==room.sim.sheet().points.size(),"Recut did not remap weights");
        room.history(true);
        expect(room.weights()==changed && room.weights()[sample]==item.skin[sample],"Undo recut lost weights");
        expect(room.samples().size()==1,"Undo recut lost captures");
        auto extended=room.pattern;
        auto extra=draft(room.sim.body(),5).panels.front();
        extra.name="Pocket trial";
        extended.panels.insert(extended.panels.begin(),extra);
        for (auto& seam:extended.seams) {++seam.a.panel;++seam.b.panel;}
        for (auto& pin:extended.pins) ++pin.panel;
        room.recut(extended);
        const auto& shifted=room.sim.sheet();
        const auto offset=shifted.points.size()-item.sheet.points.size();
        expect(offset>0 && room.weights().size()==shifted.points.size(),"Missing inserted panel weights");
        const auto same_weights=[&](std::size_t id){
            for (Id j=0;j<4;++j) {
                const auto b=changed[sample].joints[j];
                if (std::abs(influence(room.weights()[id],b)-influence(changed[sample],b))>1.e-5f) return false;
            }
            return true;
        };
        expect(same_weights(sample+offset),"Inserted panel shifted paint");
        expect(glm::length(shifted.positions[sample+offset]-original[sample])<.003f,"Inserted panel shifted fit");
        remove_ring(extended,{0,0,0});
        room.recut(extended);
        expect(same_weights(sample),"Removed panel shifted paint");
        room.reset_weights();
        expect(!room.manual(),"Reset weights");
        std::cout<<"ImGui pose, brush, history, recut, bake and weight reset OK"<<std::endl;
    }
};
void check_tailoring_editor() {
    struct Context {
        Context() { ImGui::CreateContext(); }
        ~Context() { ImGui::DestroyContext(); }
    } context;
    TailoringEditorTest{}.run();
}
} // namespace nane
