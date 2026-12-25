// Run from the project directory against the same model with 0 and 15 percent.
#include "assimpmodelclass.h"
#include <d3dcompiler.h>
#include <chrono>
#include <iostream>
#include <algorithm>
#include <array>
#include <thread>
#pragma comment(lib,"d3dcompiler.lib")
using Microsoft::WRL::ComPtr;
#define CHECK(x) if (FAILED(x)) {std::cerr << "D3D error line " << __LINE__ << std::endl;return 1;}
using Clock=std::chrono::steady_clock;
double median(std::vector<double> v){std::sort(v.begin(),v.end());return v.at(v.size()/2);}

int main(){
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    CHECK(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx))
    AssimpModelClass model;
    if(!model.Initialize(dev.Get(),ctx.Get(),"assets/model/Kevin_ClothMotion.glb",nullptr))return 2;
    if(!model.fabricEnabled)return 6;
    std::cout<<"settings "<<model.fabrics.at(0).strength<<" "<<model.fabrics.at(0).zones[1].preset<<" "<<model.fabrics.at(0).zones[2].preset<<std::endl;
    const auto& part=model.GetMeshParts().at(1);
    std::cout << "vertices "<<part.morphVertexCount<<" indices "<<part.indexCount<<std::endl;
    AnimationComponent pose;
    pose.animationIndex=model.FindAnimationIndexByName("Kevin_Run");
    if (pose.animationIndex<0) return 3;
    ComPtr<ID3DBlob> vs,ps,err;
    CHECK(D3DCompileFromFile(L"src/Render/Shader/Vs/pbr.vs",nullptr,D3D_COMPILE_STANDARD_FILE_INCLUDE,
        "PBRVertexShader","vs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&vs,&err))
    const char* flat="float4 main(float3 n:NORMAL):SV_TARGET{return float4(n*.5+.5,1);}";
    CHECK(D3DCompile(flat,strlen(flat),nullptr,nullptr,nullptr,"main","ps_5_0",0,0,&ps,nullptr))
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    CHECK(dev->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&vertex))
    CHECK(dev->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&pixel))
    D3D11_INPUT_ELEMENT_DESC format[]={
        {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,12},
        {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,20},
        {"TANGENT",0,DXGI_FORMAT_R32G32B32_FLOAT,0,32},
        {"BINORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,44},
        {"TEXCOORD",1,DXGI_FORMAT_R32G32B32A32_SINT,0,56},
        {"TEXCOORD",2,DXGI_FORMAT_R32G32B32A32_FLOAT,0,72}};
    ComPtr<ID3D11InputLayout> layout;
    CHECK(dev->CreateInputLayout(format,7,vs->GetBufferPointer(),vs->GetBufferSize(),&layout))
    ctx->IASetInputLayout(layout.Get());
    UINT stride=sizeof(AssimpModelClass::VertexType), offset=0;
    ctx->IASetVertexBuffers(0,1,&part.vertexBuffer,&stride,&offset);
    ctx->IASetIndexBuffer(part.indexBuffer,DXGI_FORMAT_R32_UINT,0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vertex.Get(),nullptr,0);
    ctx->PSSetShader(pixel.Get(),nullptr,0);
    D3D11_TEXTURE2D_DESC td{};
    td.Width=td.Height=320;td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11RenderTargetView> rt;
    CHECK(dev->CreateTexture2D(&td,nullptr,&tex))
    CHECK(dev->CreateRenderTargetView(tex.Get(),nullptr,&rt))
    ctx->OMSetRenderTargets(1,rt.GetAddressOf(),nullptr);
    D3D11_VIEWPORT viewport={0,0,320,320,0,1};
    ctx->RSSetViewports(1,&viewport);
    XMMATRIX m[3]={XMMatrixTranspose(XMMatrixTranslation(0,-1.5f,.5f)),XMMatrixIdentity(),XMMatrixIdentity()};
    D3D11_BUFFER_DESC bd={sizeof(m),D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER};
    D3D11_SUBRESOURCE_DATA init={m};
    ComPtr<ID3D11Buffer> matrices,bones;
    CHECK(dev->CreateBuffer(&bd,&init,&matrices))
    ctx->VSSetConstantBuffers(0,1,matrices.GetAddressOf());
    bd.ByteWidth=128*sizeof(XMFLOAT4X4);
    CHECK(dev->CreateBuffer(&bd,nullptr,&bones))
    ctx->VSSetConstantBuffers(8,1,bones.GetAddressOf());
    ComPtr<ID3D11Query> disjoint,start,stop;
    D3D11_QUERY_DESC q={D3D11_QUERY_TIMESTAMP_DISJOINT};
    CHECK(dev->CreateQuery(&q,&disjoint))
    q.Query=D3D11_QUERY_TIMESTAMP;
    CHECK(dev->CreateQuery(&q,&start))
    CHECK(dev->CreateQuery(&q,&stop))
    std::vector<double> times[2],diff;
    float peak=0;
    for(int trial=0;trial<34;++trial){
        double pair[2]{};
        for(int order=0;order<2;++order){
            int on=order^(trial&1);
            model.fabrics.at(0).strength=on?15.f:0.f;
            pose.currentTime=0;
            pose.outfitMotion.clear();
            for(int j=0;j<20+trial%20;++j)model.UpdateAnimation(pose,1.f/60);
            for(int i=0;i<4;i++)peak=std::max<float>(peak,fabsf(pose.outfitMotion.at(0).offset(i,model.fabrics.at(0)).y));
            XMFLOAT4X4 matrices128[128]{};
            std::copy_n(pose.finalBoneMatrices.begin(),std::min<size_t>(128,pose.finalBoneMatrices.size()),matrices128);
            ctx->UpdateSubresource(bones.Get(),0,nullptr,matrices128,0,0);
            model.BindShapeKeys(ctx.Get(),&part,&pose);
            ctx->DrawIndexed(part.indexCount,0,0);
            ctx->Begin(disjoint.Get());
            ctx->End(start.Get());
            constexpr int repeats=64;
            for(int i=0;i<repeats;++i)ctx->DrawIndexed(part.indexCount,0,0);
            ctx->End(stop.Get());
            ctx->End(disjoint.Get());
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT data{};
            UINT64 a=0,b=0;
            auto fetch=[&](ID3D11Query* query,auto& out){
                HRESULT hr;
                while((hr=ctx->GetData(query,&out,sizeof(out),0))==S_FALSE)std::this_thread::yield();
                return hr;
            };
            CHECK(fetch(disjoint.Get(),data))
            CHECK(fetch(start.Get(),a))
            CHECK(fetch(stop.Get(),b))
            if(data.Disjoint || b<=a || !data.Frequency)continue;
            pair[on]=1e6*double(b-a)/data.Frequency/repeats;
        }
        if(trial>=4 && pair[0] && pair[1]){
            for(int j=0;j<2;j++) times[j].push_back(pair[j]);
            diff.push_back(pair[1]-pair[0]);
        }
    }
    std::cout<<"peak "<<peak<<" GPU us "<<median(times[0])<<" "<<median(times[1])<<" paired delta "<<median(diff)<<" n "<<diff.size()<<std::endl;
    if(peak<=.0001f)return 5;
    std::vector<double> cpu[2],gap;
    for(int i=0;i<16;++i){
        double pair[2]{};
        for(int j=0;j<2;j++){
            int on=j^(i&1);
            model.fabrics.at(0).strength=on?15:0;
            pose.currentTime=0;pose.outfitMotion.clear();
            auto t=Clock::now();
            for(int k=0;k<500;k++) model.UpdateAnimation(pose,1.f/60);
            pair[on]=std::chrono::duration<double,std::micro>(Clock::now()-t).count()/500;
            cpu[on].push_back(pair[on]);
        }
        gap.push_back(pair[1]-pair[0]);
    }
    std::cout<<"animation CPU us "<<median(cpu[0])<<" "<<median(cpu[1])<<" paired delta "<<median(gap)<<std::endl;
    return 0;
}
