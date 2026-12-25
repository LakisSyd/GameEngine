// Standalone check with the same Assimp flags as AssimpModelClass.
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>
#include <iostream>
#include <fstream>
#include <map>
#include <string>
#include <cmath>
#include <stdexcept>
using namespace std;

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    for (int file = 2; file < argc; ++file) {
        Assimp::Importer importer;
        auto scene = importer.ReadFile(argv[file], aiProcess_Triangulate |
            aiProcess_ConvertToLeftHanded | aiProcess_CalcTangentSpace |
            aiProcess_GenSmoothNormals | aiProcess_LimitBoneWeights);
        if (!scene) { cerr << importer.GetErrorString(); return 3; }
        ifstream ref(argv[1]);
        string name;
        int count;
        double fps;
        if (!(ref >> name >> count >> fps)) return 4;
        const aiAnimation* clip = nullptr;
        for (unsigned j=0; j<scene->mNumAnimations; ++j)
            if (name == scene->mAnimations[j]->mName.C_Str()) clip = scene->mAnimations[j];
        if (!clip || clip->mNumChannels != 65 || !clip->mTicksPerSecond ||
            abs(clip->mDuration/clip->mTicksPerSecond - (count-1)/fps) > 1e-5) return 5;
        float maxError = 0;
        for (int frame=0; frame<count; ++frame) {
            map<string, aiMatrix4x4> local, global;
            for (unsigned j=0; j<clip->mNumChannels; ++j) {
                auto c = clip->mChannels[j];
                if (c->mNumPositionKeys != count || c->mNumRotationKeys != count ||
                    abs(c->mPositionKeys[frame].mTime/clip->mTicksPerSecond - frame/fps)>1e-5) return 6;
                local[c->mNodeName.C_Str()] = aiMatrix4x4(aiVector3D(1,1,1),
                    c->mRotationKeys[frame].mValue, c->mPositionKeys[frame].mValue);
            }
            auto walk = [&](auto&& self, aiNode* node, aiMatrix4x4 parent) -> void {
                string key = node->mName.C_Str();
                auto m = parent * (local.count(key) ? local.at(key) : node->mTransformation);
                global[key] = m;
                for (unsigned j=0; j<node->mNumChildren; ++j) self(self,node->mChildren[j],m);
            };
            walk(walk, scene->mRootNode, aiMatrix4x4());
            for (int j=0; j<65; ++j) {
                string bone;
                if (!(ref>>bone) || !global.count(bone)) return 7;
                for (int r=0; r<3; ++r) for(int col=0; col<4; ++col) {
                    float value;
                    if (!(ref>>value)) return 8;
                    float error = abs(global[bone][r][col] - value);
                    if (!isfinite(error)) return 9;
                    maxError = max(maxError,error);
                }
            }
        }
        cout<<argv[file]<<" clips="<<scene->mNumAnimations<<" frames="<<count<<" max matrix error="<<maxError<<endl;
        if (maxError > 1e-4) return 10;
    }
}
