#include "stdafx.h"
#include "scene_script_runtime.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>

namespace {
static std::string trim(const std::string &value){size_t first=value.find_first_not_of(" \t\r\n");if(first==std::string::npos)return std::string();size_t last=value.find_last_not_of(" \t\r\n");return value.substr(first,last-first+1);}
static std::string lower(const std::string &value){std::string result=value;std::transform(result.begin(),result.end(),result.begin(),[](unsigned char c){return (char)std::tolower(c);});return result;}
static std::string variableKey(std::string value){value=trim(value);if(!value.empty()&&(value[value.size()-1]=='#'||value[value.size()-1]=='$'||value[value.size()-1]=='%'))value.resize(value.size()-1);return lower(value);}
static bool startsWith(const std::string &value,const char *prefix){return value.size()>=strlen(prefix)&&_strnicmp(value.c_str(),prefix,strlen(prefix))==0;}
static void copyText(char *dst,const std::string &src){strncpy_s(dst,128,src.c_str(),_TRUNCATE);}

class ExpressionParser{
public:
	ExpressionParser(const std::string &text,const std::vector<SceneScriptField> &fields,float delta):source(text),values(fields),dt(delta),position(0){}
	float parse(){float value=parseExpression();skipSpace();return position<source.size()?0:value;}
private:
	const std::string &source;
	const std::vector<SceneScriptField> &values;
	float dt;
	size_t position;
	void skipSpace(){while(position<source.size()&&isspace((unsigned char)source[position]))++position;}
	float parseExpression(){float value=parseTerm();for(;;){skipSpace();if(position>=source.size())return value;char op=source[position];if(op!='+'&&op!='-')return value;++position;float rhs=parseTerm();value=op=='+'?value+rhs:value-rhs;}}
	float parseTerm(){float value=parseFactor();for(;;){skipSpace();if(position>=source.size())return value;char op=source[position];if(op!='*'&&op!='/')return value;++position;float rhs=parseFactor();if(op=='*')value*=rhs;else if(fabsf(rhs)>.000001f)value/=rhs;else value=0;}}
	float parseFactor(){skipSpace();if(position>=source.size())return 0;if(source[position]=='+'||source[position]=='-'){char op=source[position++];float value=parseFactor();return op=='-'?-value:value;}if(source[position]=='('){++position;float value=parseExpression();skipSpace();if(position<source.size()&&source[position]==')')++position;return value;}if(isdigit((unsigned char)source[position])||source[position]=='.'){char *end=0;float value=(float)strtod(source.c_str()+position,&end);position=(size_t)(end-source.c_str());return value;}if(isalpha((unsigned char)source[position])||source[position]=='_'){size_t start=position;while(position<source.size()&&(isalnum((unsigned char)source[position])||source[position]=='_'||source[position]=='#'||source[position]=='$'||source[position]=='%'))++position;std::string key=variableKey(source.substr(start,position-start));skipSpace();if(position+1<source.size()&&source[position]=='('&&source[position+1]==')'){position+=2;if(key=="deltatime")return dt;}for(size_t i=0;i<values.size();++i)if(values[i].numeric&&variableKey(values[i].name)==key)return values[i].number;return 0;}++position;return 0;}
};

static std::vector<std::string> splitArguments(const std::string &source){std::vector<std::string> args;std::string current;int depth=0;bool quoted=false;for(size_t i=0;i<source.size();++i){char c=source[i];if(c=='"'&&(i==0||source[i-1]!='\\'))quoted=!quoted;if(!quoted&&c=='(')++depth;else if(!quoted&&c==')')--depth;if(c==','&&!quoted&&depth==0){args.push_back(trim(current));current.clear();}else current+=c;}if(!trim(current).empty())args.push_back(trim(current));return args;}
static float evaluate(const std::string &expr,const std::vector<SceneScriptField>&fields,float dt){ExpressionParser parser(expr,fields,dt);return parser.parse();}
static bool parseGlobal(const std::string &line,const std::string &scriptPath,SceneScriptField &field){std::string source=trim(line);if(!startsWith(source,"Global "))return false;size_t start=6;while(start<source.size()&&isspace((unsigned char)source[start]))++start;size_t end=start;while(end<source.size()&&(isalnum((unsigned char)source[end])||source[end]=='_'))++end;if(end==start)return false;size_t equal=source.find('=',end);if(equal==std::string::npos)return false;std::string value=trim(source.substr(equal+1));size_t comment=value.find(';');if(comment!=std::string::npos)value=trim(value.substr(0,comment));if(value.empty())return false;field.scriptPath=scriptPath;field.name=source.substr(start,end-start);copyText(field.text,value);char *numberEnd=0;double number=strtod(value.c_str(),&numberEnd);while(numberEnd&&isspace((unsigned char)*numberEnd))++numberEnd;field.numeric=numberEnd&&numberEnd!=value.c_str()&&!*numberEnd;if(field.numeric)field.number=(float)number;return true;}
static std::string functionName(const std::string &line){std::string value=trim(line);if(!startsWith(value,"Function "))return std::string();value=trim(value.substr(9));size_t end=value.find_first_of(" (\t");if(end!=std::string::npos)value.resize(end);return lower(value);}
static bool isSelfTarget(const std::string &value){std::string target=trim(value);if(target.size()>=2&&target[0]=='"'&&target[target.size()-1]=='"')target=target.substr(1,target.size()-2);return _stricmp(target.c_str(),"Self")==0||target=="0";}
static void executeStatement(const std::string &raw,SceneScriptBinding &binding,float dt){std::string line=trim(raw);size_t comment=line.find(';');if(comment!=std::string::npos)line=trim(line.substr(0,comment));if(line.empty()||startsWith(line,"Rem "))return;size_t commandEnd=line.find_first_of(" (\t");std::string command=lower(commandEnd==std::string::npos?line:line.substr(0,commandEnd));std::string arguments=commandEnd==std::string::npos?std::string():trim(line.substr(commandEnd));if(!arguments.empty()&&arguments[0]=='('&&arguments[arguments.size()-1]==')')arguments=arguments.substr(1,arguments.size()-2);
	if(command=="turnentity"||command=="rotateentity"||command=="positionentity"||command=="moveentity"||command=="translateentity"||command=="scaleentity"){std::vector<std::string> args=splitArguments(arguments);if(args.size()<4||!isSelfTarget(args[0]))return;float x=evaluate(args[1],binding.fields,dt),y=evaluate(args[2],binding.fields,dt),z=evaluate(args[3],binding.fields,dt);SceneScriptTransform&t=binding.transform;if(command=="turnentity"){t.rx+=x;t.ry+=y;t.rz+=z;}else if(command=="rotateentity"){t.rx=x;t.ry=y;t.rz=z;}else if(command=="positionentity"){t.x=x;t.y=y;t.z=z;}else if(command=="moveentity"||command=="translateentity"){t.x+=x;t.y+=y;t.z+=z;}else{t.sx=x;t.sy=y;t.sz=z;}return;}
	size_t equal=line.find('=');if(equal!=std::string::npos){std::string key=variableKey(line.substr(0,equal));float value=evaluate(line.substr(equal+1),binding.fields,dt);for(size_t i=0;i<binding.fields.size();++i)if(binding.fields[i].numeric&&variableKey(binding.fields[i].name)==key){binding.fields[i].number=value;sprintf_s(binding.fields[i].text,sizeof(binding.fields[i].text),"%g",value);break;}}
}
}

SceneScriptRuntime::SceneScriptRuntime(){}
void SceneScriptRuntime::beginPlay(){programs.clear();startedInstances.clear();}
void SceneScriptRuntime::stop(){programs.clear();startedInstances.clear();}
bool SceneScriptRuntime::loadFields(const std::string &filePath,const std::string &relativePath,std::vector<SceneScriptField> &fields){fields.clear();std::ifstream input(filePath.c_str());if(!input)return false;std::string line;while(std::getline(input,line)){SceneScriptField field;if(parseGlobal(line,relativePath,field))fields.push_back(field);}return true;}
SceneScriptRuntime::Program *SceneScriptRuntime::loadProgram(const std::string &filePath){for(size_t i=0;i<programs.size();++i)if(_stricmp(programs[i].filePath.c_str(),filePath.c_str())==0)return &programs[i];Program program;program.filePath=filePath;std::ifstream input(filePath.c_str());if(!input)return 0;enum Section{Outside,Start,Update};Section section=Outside;std::string line;while(std::getline(input,line)){std::string clean=trim(line);if(clean.empty())continue;std::string name=functionName(clean);if(!name.empty()){section=name=="start"?Start:name=="update"?Update:Outside;continue;}if(startsWith(clean,"End Function")){section=Outside;continue;}if(section==Start)program.startLines.push_back(clean);else if(section==Update)program.updateLines.push_back(clean);}program.loaded=true;programs.push_back(program);return &programs.back();}
bool SceneScriptRuntime::update(SceneScriptBinding &binding,float deltaSeconds){Program *program=loadProgram(binding.filePath);if(!program)return false;std::string key=binding.instanceKey+"|"+binding.filePath;bool started=std::find(startedInstances.begin(),startedInstances.end(),key)!=startedInstances.end();if(!started){for(size_t i=0;i<program->startLines.size();++i)executeStatement(program->startLines[i],binding,deltaSeconds);startedInstances.push_back(key);}for(size_t i=0;i<program->updateLines.size();++i)executeStatement(program->updateLines[i],binding,deltaSeconds);return true;}
