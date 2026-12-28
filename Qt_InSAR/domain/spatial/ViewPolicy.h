#pragma once
namespace spatial {
enum class ViewCommand { FirstLayer, Project, Canvas, Follow, MatchProduct, ZoomProduct };
struct ViewPolicy {
    bool initialized=false;
    bool following=true;
    struct Plan { bool project,canvas,fit,follow; };
    Plan plan(ViewCommand cmd)const{
        switch(cmd){
        case ViewCommand::FirstLayer:return {!initialized,!initialized&&following,false,following};
        case ViewCommand::Project:return {true,following,false,following};
        case ViewCommand::Follow:return {false,true,false,true};
        case ViewCommand::ZoomProduct:return {false,true,true,false};
        default:return {false,true,false,false};
        }
    }
    void commit(Plan p){
        initialized=initialized||p.project||p.follow;
        following=p.follow;
    }
};
}
