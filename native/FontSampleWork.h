#pragma once
#include "FontSampleRaster.h"
#include <climits>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string_view>
#include <thread>
#include <vector>

// The font, Direct2D and WIC objects stay on these worker threads. Only CPU pixels
// cross to the render thread, which owns the Direct3D textures.
class FontSampleWork {
public:
    struct Sample {
        FontSampleRaster::Result status;
        std::vector<unsigned char> pixels;
        int frame=0;
        float measuredWidth=0;
    };
private:
    struct Job {
        uint64_t scope;
        HWND owner;
        int frame;
        std::string id;
        std::wstring sample;
        std::wstring (*toWide)(std::string_view);
        int width,height;
        float em;
        std::string faceId;
    };
    std::mutex lock;
    std::condition_variable changed;
    std::deque<Job> queued;
    std::map<std::string,Sample> ready;
    std::set<std::pair<uint64_t,std::string>> running;
    uint64_t scope=0;
    HWND owner=nullptr,notifyWindow=nullptr,warmupOwner=nullptr;
    uint64_t warmupGen=0,trimGen=0;
    bool notifyPosted=false;
    int frame=0;
    bool stop=false;
    std::vector<std::thread> workers;
    static constexpr size_t workerCount=2;
    static constexpr size_t maxPending=96;
    static constexpr size_t maxReady=128;
    static constexpr UINT notifyMessage=WM_APP+42;

    void pruneStaleLocked(){
        for(auto it=queued.begin();it!=queued.end();){
            if(it->scope!=scope || it->frame+16<frame)it=queued.erase(it);
            else ++it;
        }
    }

    void run(){
        const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        {
            FontSampleRaster raster;
            HWND previousOwner=nullptr;
            uint64_t seenWarmup=0,seenTrim=0;
            for(;;){
                std::unique_lock guard(lock);
                changed.wait(guard,[&]{return stop || !queued.empty() || seenWarmup!=warmupGen || seenTrim!=trimGen;});
                if(stop)break;
                if(queued.empty() && seenTrim!=trimGen){
                    seenTrim=trimGen;
                    guard.unlock();
                    raster.trimIdle();
                    continue;
                }
                if(queued.empty() && seenWarmup!=warmupGen){
                    seenWarmup=warmupGen;
                    HWND warmTarget=warmupOwner;
                    guard.unlock();
                    if(SUCCEEDED(com)){
                        raster.warmup(warmTarget);
                        previousOwner=warmTarget;
                    }
                    continue;
                }
                size_t bestIdx=0;
                int bestFrame=INT_MIN;
                for(size_t i=0;i<queued.size();++i){
                    if(queued[i].frame>bestFrame){
                        bestFrame=queued[i].frame;
                        bestIdx=i;
                    }
                }
                auto job=std::move(queued[bestIdx]);
                queued.erase(queued.begin()+bestIdx);
                const std::pair<uint64_t,std::string> runKey{job.scope,job.id};
                running.insert(runKey);
                seenWarmup=warmupGen;
                guard.unlock();
                Sample result{FontSampleRaster::Result::unavailable,{}};
                if(SUCCEEDED(com)){
                    if(previousOwner!=job.owner){raster.setPhotoshopOwner(job.owner);previousOwner=job.owner;}
                    // Convert only jobs actually rasterized, never repeated
                    // requests for queued, running or already finished rows.
                    const auto face=job.toWide(job.faceId.empty()?job.id:job.faceId);
                    result.status=raster.render(face,job.sample,job.width,job.height,job.em,result.pixels,job.faceId.empty()?nullptr:&result.measuredWidth);
                }
                guard.lock();
                running.erase(runKey);
                result.frame=std::max(job.frame,frame);
                HWND wake=nullptr;
                // A slow first font can span many frames. Never throw its
                // result away just because the same row kept requesting it.
                if(job.scope==scope && ready.size()<maxReady){
                    ready.emplace(std::move(job.id),std::move(result));
                    if(notifyWindow && !notifyPosted){notifyPosted=true;wake=notifyWindow;}
                }
                guard.unlock();
                if(wake)PostMessageW(wake,notifyMessage,0,0);
            }
        }
        if(SUCCEEDED(com))CoUninitialize();
    }
public:
    FontSampleWork(){
        workers.reserve(workerCount);
        for(size_t i=0;i<workerCount;++i)workers.emplace_back(&FontSampleWork::run,this);
    }
    ~FontSampleWork(){
        {std::lock_guard guard(lock);stop=true;}
        changed.notify_all();
        for(auto& w:workers)if(w.joinable())w.join();
    }
    void warmup(HWND workspace){
        std::lock_guard guard(lock);
        warmupOwner=workspace;
        ++warmupGen;
        changed.notify_all();
    }
    void trimIdle(){
        std::lock_guard guard(lock);
        queued.clear();ready.clear();notifyPosted=false;
        ++trimGen;
        changed.notify_all();
    }
    uint64_t begin(HWND workspace,HWND notify=nullptr){
        std::lock_guard guard(lock);
        owner=workspace;notifyWindow=notify;notifyPosted=false;
        queued.clear();ready.clear();frame=0;
        return ++scope;
    }
    void cancel(uint64_t ticket){
        std::lock_guard guard(lock);
        if(ticket==scope){++scope;queued.clear();ready.clear();notifyPosted=false;}
    }
    bool hasPending(uint64_t ticket){
        std::lock_guard guard(lock);
        if(ticket!=scope)return false;
        if(!queued.empty() || notifyPosted)return true;
        for(const auto& item:running)if(item.first==scope)return true;
        return false;
    }
    void nextFrame(uint64_t ticket,int currentFrame){
        std::lock_guard guard(lock);
        if(ticket!=scope)return;
        frame=currentFrame;notifyPosted=false;
        pruneStaleLocked();
        for(auto it=ready.begin();it!=ready.end();){
            if(it->second.frame+30<frame)it=ready.erase(it);
            else ++it;
        }
    }
    void enqueueLocked(int priorityFrame,const std::string& id,std::wstring (*toWide)(std::string_view),const std::wstring& sample,
                       int width,int height,float em,const std::string& faceId={}){
        if(running.count({scope,id}))return;
        for(auto& job:queued){
            if(job.id==id){
                if(priorityFrame>job.frame)job.frame=priorityFrame;
                return;
            }
        }
        if(queued.size()>=maxPending){
            size_t worstIdx=0;
            int worstFrame=INT_MAX;
            for(size_t i=0;i<queued.size();++i){
                if(queued[i].frame<worstFrame){
                    worstFrame=queued[i].frame;
                    worstIdx=i;
                }
            }
            if(priorityFrame<=worstFrame)return;
            queued.erase(queued.begin()+worstIdx);
        }
        queued.push_back({scope,owner,priorityFrame,id,sample,toWide,width,height,em,faceId});
        changed.notify_one();
    }
    std::optional<Sample> request(uint64_t ticket,int currentFrame,const std::string& id,
                                  std::wstring (*toWide)(std::string_view),const std::wstring& sample,int width,int height,float em,const std::string& faceId={}){
        std::lock_guard guard(lock);
        if(ticket!=scope)return {};
        frame=currentFrame;
        if(auto found=ready.find(id);found!=ready.end()){
            auto result=std::move(found->second);ready.erase(found);
            return result;
        }
        enqueueLocked(currentFrame,id,toWide,sample,width,height,em,faceId);
        return {};
    }
    void prefetch(uint64_t ticket,int currentFrame,const std::string& id,
                  std::wstring (*toWide)(std::string_view),const std::wstring& sample,int width,int height,float em){
        std::lock_guard guard(lock);
        if(ticket!=scope)return;
        if(ready.find(id)!=ready.end())return;
        // Lower priority than currently visible rows so visible samples always win.
        enqueueLocked(currentFrame-1,id,toWide,sample,width,height,em);
    }
};

inline std::optional<FontSampleWork>& fontSampleOwner(){
    static std::optional<FontSampleWork> worker;
    return worker;
}

inline FontSampleWork& fontSampleWork(){
    auto& worker=fontSampleOwner();
    if(!worker)worker.emplace();
    return *worker;
}
