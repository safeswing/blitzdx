#ifndef SCENE_BUILDER_H
#define SCENE_BUILDER_H

#include <string>
#include <vector>

struct SceneBuildObject{
	std::string type;
	std::vector<std::string> components;
	int parentIndex;
	float x,y,z,rx,ry,rz,sx,sy,sz;
	float lightIntensity,lightRange,spotAngle,lightR,lightG,lightB;
	float cameraFov,cameraNear,cameraFar;
};

class SceneBuilder{
public:
	static bool writeBlitzBasic(const std::string &path,const std::string &title,const std::vector<SceneBuildObject> &objects,std::string &errorMessage);
};

#endif
