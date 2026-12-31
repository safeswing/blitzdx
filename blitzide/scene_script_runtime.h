#ifndef SCENE_SCRIPT_RUNTIME_H
#define SCENE_SCRIPT_RUNTIME_H

#include <string>
#include <vector>

struct SceneScriptField{
	std::string scriptPath;
	std::string name;
	bool numeric;
	float number;
	char text[128];
	SceneScriptField():numeric(false),number(0){text[0]=0;}
};

struct SceneScriptTransform{
	float x,y,z,rx,ry,rz,sx,sy,sz;
	SceneScriptTransform():x(0),y(0),z(0),rx(0),ry(0),rz(0),sx(1),sy(1),sz(1){}
};

struct SceneScriptBinding{
	std::string filePath;
	std::string instanceKey;
	SceneScriptTransform transform;
	std::vector<SceneScriptField> fields;
};

class SceneScriptRuntime{
public:
	SceneScriptRuntime();
	void beginPlay();
	void stop();
	bool update(SceneScriptBinding &binding,float deltaSeconds);
	static bool loadFields(const std::string &filePath,const std::string &relativePath,std::vector<SceneScriptField> &fields);
private:
	struct Program{
		std::string filePath;
		std::vector<std::string> startLines;
		std::vector<std::string> updateLines;
		bool loaded;
		Program():loaded(false){}
	};
	std::vector<Program> programs;
	std::vector<std::string> startedInstances;
	Program *loadProgram(const std::string &filePath);
};

#endif
