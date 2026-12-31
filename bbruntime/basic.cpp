
#include "std.h"
#include "bbsys.h"

//how many strings allocated
static int stringCnt;

//how many objects new'd but not deleted
static int objCnt;

//how many objects deleted but not released
static int unrelObjCnt;

static int bbElementSize(int type) {
	return type==BBTYPE_STR || type==BBTYPE_CSTR || type==BBTYPE_OBJ || type==BBTYPE_VEC
		? static_cast<int>(sizeof(void*)) : 4;
}

static int bbObjectHeaderSize() {
#ifdef _WIN64
	// BBObj remains packed for the runtime type descriptors; align the
	// separately allocated field block and each pooled object to pointer width.
	const int alignment=static_cast<int>(sizeof(void*));
	return (static_cast<int>(sizeof(BBObj))+alignment-1)&~(alignment-1);
#else
	return static_cast<int>(sizeof(BBObj));
#endif
}

//how many objects to alloc per block
static const int OBJ_NEW_INC=512;

//how many strings to alloc per block
static const int STR_NEW_INC=512;

//current data ptr
static BBData *dataPtr;

//chunks of mem - WHAT THE FUCK WAS I ON?!?!?!?
//static list<char*> memBlks;

//strings
static BBStr usedStrs,freeStrs;

//object handle number
static int next_handle;

//object<->handle maps
static map<int,BBObj*> handle_map;
static map<BBObj*,int> object_map;

static BBType _bbIntType(BBTYPE_INT);
static BBType _bbFltType(BBTYPE_FLT);
static BBType _bbStrType(BBTYPE_STR);
static BBType _bbCStrType(BBTYPE_CSTR);

static void *bbMalloc(int size) {
	return malloc(size);
/*
	char *c=d_new char[ size ];
	memBlks.push_back(c);
	return c;
*/
}

static void bbFree(void *q) {
	free(q);
/*
	if(!q) return;
	char *c=(char*)q;
	memBlks.remove(c);
	delete [] c;
*/
}

static void removeStr(BBStr *str) {
	str->next->prev=str->prev;
	str->prev->next=str->next;
}

static void insertStr(BBStr *str, BBStr *next) {
	str->next=next;
	str->prev=next->prev;
	str->prev->next=str;
	next->prev=str;
}

void *BBStr::operator new(size_t size) {
	if(freeStrs.next==&freeStrs) {
		BBStr *t=(BBStr*)bbMalloc(sizeof(BBStr)*STR_NEW_INC);
		for(int k=0;k<STR_NEW_INC;++k) insertStr(t++,&freeStrs);
	}
	BBStr *t = freeStrs.next;
	removeStr(t); insertStr(t, &usedStrs);
	return t;
}

void BBStr::operator delete(void *q) {
	if(!q) return;
	BBStr *t = (BBStr*)q;
	removeStr(t); insertStr(t,&freeStrs);
}

BBStr::BBStr() {
	++stringCnt;
}

BBStr::BBStr(const char *s):string(s) {
	++stringCnt;
}

BBStr::BBStr(const char *s,int n):string(s,n) {
	++stringCnt;
}

BBStr::BBStr(const BBStr &s):string(s) {
	++stringCnt;
}

BBStr::BBStr(const string &s):string(s) {
	++stringCnt;
}

BBStr &BBStr::operator=(const char *s) {
	string::operator=(s);return *this;
}

BBStr &BBStr::operator=(const BBStr &s) {
	string::operator=(s);return *this;
}

BBStr &BBStr::operator=(const string &s) {
	string::operator=(s);return *this;
}

BBStr::~BBStr() {
	--stringCnt;
}

BBStr *_bbStrLoad(BBStr **var) {
	return *var ? d_new BBStr(**var) : d_new BBStr();
}

void _bbStrRelease(BBStr *str) {
	delete str;
}

void _bbStrStore(BBStr **var,BBStr *str) {
	_bbStrRelease(*var);*var=str;
}

BBStr *_bbStrConcat(BBStr *s1,BBStr *s2) {
	*s1+=*s2;delete s2;return s1;
}

int _bbStrCompare(BBStr *lhs,BBStr *rhs) {
	int n=lhs->compare(*rhs);
	delete lhs;delete rhs;return n;
}

int _bbStrToInt(BBStr *s) {
	int n=atoi(*s);
	delete s;return n;
}

BBStr *_bbStrFromInt(int n) {
	return d_new BBStr(itoa(n));
}

float _bbStrToFloat(BBStr *s) {
	float n=(float)atof(*s);
	delete s;return n;
}

BBStr *_bbStrFromFloat(float n) {
	return d_new BBStr(ftoa(n));
}

BBStr *_bbStrConst(const char *s) {
	return d_new BBStr(s);
}

void * _bbVecAlloc(BBVecType *type) {
	const int bytes=type->size*bbElementSize(type->elementType->type);
	void *vec=bbMalloc(bytes);
	memset(vec,0,bytes);
	return vec;
}

void _bbVecFree(void *vec,BBVecType *type) {
	if(type->elementType->type==BBTYPE_STR) {
		BBStr **p=(BBStr**)vec;
		for(int k=0;k<type->size;++p,++k) {
			if(*p) _bbStrRelease(*p);
		}
	}else if(type->elementType->type==BBTYPE_OBJ) {
		BBObj **p=(BBObj**)vec;
		for(int k=0;k<type->size;++p,++k) {
			if(*p) _bbObjRelease(*p);
		}
	}else if(type->elementType->type==BBTYPE_VEC) {
		void **p=(void**)vec;
		for(int k=0;k<type->size;++p,++k) {
			if(*p) _bbVecFree(*p,(BBVecType*)type->elementType);
		}
	}
	bbFree(vec);
}

void _bbVecBoundsEx() {
	RTEX("Blitz array index out of bounds");
}

void _bbUndimArray(BBArray *array) {
	if(void *t=array->data) {
		if(array->elementType==BBTYPE_STR) {
			BBStr **p=(BBStr**)t;
			int size=array->scales[array->dims-1];
			for(int k=0;k<size;++p,++k) {
				if(*p) _bbStrRelease(*p);
			}
		}else if(array->elementType==BBTYPE_OBJ) {
			BBObj **p=(BBObj**)t;
			int size=array->scales[array->dims-1];
			for(int k=0;k<size;++p,++k) {
				if(*p) _bbObjRelease(*p);
			}
		}
#ifdef _WIN64
		if(array->elementType==BBTYPE_VEC && array->elementTypeInfo) {
			void **p=(void**)t;
			int size=array->scales[array->dims-1];
			for(int k=0;k<size;++k,++p) {
				if(*p) _bbVecFree(*p,(BBVecType*)array->elementTypeInfo);
			}
		}
#endif
		bbFree(t);
		array->data=0;
	}
}

void _bbDimArray(BBArray *array) {
	int k;
	for(k=0;k<array->dims;++k) ++array->scales[k];
	for(k=1;k<array->dims;++k) {
		array->scales[k]*=array->scales[k-1];
	}
	int size=array->scales[array->dims-1];
	const int bytes=size*bbElementSize(array->elementType);
	array->data=bbMalloc(bytes);
	memset(array->data,0,bytes);
}

void _bbArrayBoundsEx() {
	RTEX("Array index out of bounds");
}

static void unlinkObj(BBObj *obj) {
	obj->next->prev=obj->prev;
	obj->prev->next=obj->next;
}

static void insertObj(BBObj *obj,BBObj *next) {
	obj->next=next;
	obj->prev=next->prev;
	next->prev->next=obj;
	next->prev=obj;
}

BBObj *_bbObjNew(BBObjType *type) {
	if(type->free.next==&type->free) {
		const int headerSize=bbObjectHeaderSize();
		const int obj_size=headerSize+type->fieldCnt*sizeof(BBField);
		BBObj *o=(BBObj*)bbMalloc(obj_size*OBJ_NEW_INC);
		for(int k=0;k<OBJ_NEW_INC;++k) {
			insertObj(o,&type->free);
			o=(BBObj*)((char*)o+obj_size);
		}
	}
	BBObj *o=type->free.next;
	unlinkObj(o);
	o->type=type;
	o->ref_cnt=1;
	o->fields=(BBField*)((char*)o+bbObjectHeaderSize());
	for(int k=0;k<type->fieldCnt;++k) {
		memset(&o->fields[k],0,sizeof(BBField));
		switch(type->fieldTypes[k]->type) {
		case BBTYPE_VEC:
			o->fields[k].VEC=_bbVecAlloc((BBVecType*)type->fieldTypes[k]);
			break;
		default:
			o->fields[k].INT=0;
		}
	}
	insertObj(o,&type->used);
	++unrelObjCnt;
	++objCnt;
	return o;
}

void _bbObjDelete(BBObj *obj) {
	if(!obj) return;
	BBField *fields=obj->fields;
	if(!fields) return;
	BBObjType *type=obj->type;
	for(int k=0;k<type->fieldCnt;++k) {
		switch(type->fieldTypes[k]->type) {
		case BBTYPE_STR:
			_bbStrRelease(fields[k].STR);
			break;
		case BBTYPE_OBJ:
			_bbObjRelease(fields[k].OBJ);
			break;
		case BBTYPE_VEC:
			_bbVecFree(fields[k].VEC,(BBVecType*)type->fieldTypes[k]);
			break;
		}
	}
	map<BBObj*,int>::iterator it=object_map.find(obj);
	if(it!=object_map.end()) {
		handle_map.erase(it->second);
		object_map.erase(it);
	}
	obj->fields=0;
	_bbObjRelease(obj);
	--objCnt;
}

void _bbObjDeleteEach(BBObjType *type) {
	BBObj *obj=type->used.next;
	while(obj->type) {
		BBObj *next=obj->next;
		if(obj->fields) _bbObjDelete(obj);
		obj=next;
	}
}

extern void bbDebugLog(BBStr *t);
extern void bbStop();

void _bbObjRelease(BBObj *obj) {
	if(!obj || --obj->ref_cnt) return;
	unlinkObj(obj);
	insertObj(obj,&obj->type->free);
	--unrelObjCnt;
}

void _bbObjStore(BBObj **var,BBObj *obj) {
	if(obj) ++obj->ref_cnt;	//do this first incase of self-assignment
	_bbObjRelease(*var);
	*var=obj;
}

// Generic List<T> storage used by BlitzSharp. Values remain in the same
// pointer-sized slots used by object fields and vectors, while the element
// descriptor controls copying, comparison, and release.
struct BBList{
	int ref_cnt,count,capacity;
	BBType *elementType;
	BBField *items;
};

static void bbListReleaseValue(BBType *type,BBField *value){
	if(!type || !value) return;
	if(type->type==BBTYPE_STR) _bbStrRelease(value->STR);
	else if(type->type==BBTYPE_OBJ) _bbObjRelease(value->OBJ);
}

static void bbListStoreValue(BBType *type,BBField *dest,const void *source){
	switch(type->type){
	case BBTYPE_FLT: dest->FLT=*(const float*)source; break;
	case BBTYPE_STR:{
		BBStr *value=*(BBStr* const*)source;
		dest->STR=value ? d_new BBStr(*value) : 0;
		break;
	}
	case BBTYPE_OBJ:{
		BBObj *value=*(BBObj* const*)source;
		_bbObjStore(&dest->OBJ,value);
		break;
	}
	default: dest->INT=*(const int*)source; break;
	}
}

static bool bbListValuesEqual(BBType *type,const BBField *lhs,const void *rhs){
	switch(type->type){
	case BBTYPE_FLT: return lhs->FLT==*(const float*)rhs;
	case BBTYPE_STR:{
		BBStr *value=*(BBStr* const*)rhs;
		if(lhs->STR==value) return true;
		return lhs->STR && value && lhs->STR->compare(*value)==0;
	}
	case BBTYPE_OBJ: return lhs->OBJ==*(BBObj* const*)rhs;
	default: return lhs->INT==*(const int*)rhs;
	}
}

BBList *_bbListNew(BBType *elementType){
	if(!elementType) RTEX("List<T> has no element type");
	BBList *list=d_new BBList;
	// The expression result is borrowed until it is stored in a List<T> slot;
	// the first store takes ownership by incrementing this from zero.
	list->ref_cnt=0;list->count=0;list->capacity=0;list->elementType=elementType;list->items=0;
	return list;
}

void _bbListRelease(BBList *list){
	if(!list || --list->ref_cnt) return;
	for(int k=0;k<list->count;++k) bbListReleaseValue(list->elementType,&list->items[k]);
	bbFree(list->items);
	delete list;
}

void _bbListStore(BBList **var,BBList *list){
	if(list) ++list->ref_cnt;
	_bbListRelease(*var);
	*var=list;
}

int _bbListCount(BBList *list){
	if(!list) RTEX("Null List<T> object");
	return list->count;
}

BBField *_bbListAt(BBList *list,int index){
	if(!list) RTEX("Null List<T> object");
	if(index<0 || index>=list->count) RTEX("List<T> index out of bounds");
	return &list->items[index];
}

static void bbListGrow(BBList *list){
	if(list->count<list->capacity) return;
	int capacity=list->capacity ? list->capacity*2 : 8;
	BBField *items=(BBField*)bbMalloc(capacity*sizeof(BBField));
	if(list->count) memcpy(items,list->items,list->count*sizeof(BBField));
	bbFree(list->items);
	list->items=items;list->capacity=capacity;
}

int _bbListAdd(BBList *list,const void *value,BBType *elementType){
	if(!list || list->elementType!=elementType) RTEX("List<T> element type mismatch");
	bbListGrow(list);
	memset(&list->items[list->count],0,sizeof(BBField));
	bbListStoreValue(list->elementType,&list->items[list->count],value);
	++list->count;
	return list->count;
}

int _bbListRemove(BBList *list,const void *value,BBType *elementType){
	if(!list || list->elementType!=elementType) RTEX("List<T> element type mismatch");
	for(int k=0;k<list->count;++k){
		if(!bbListValuesEqual(list->elementType,&list->items[k],value)) continue;
		bbListReleaseValue(list->elementType,&list->items[k]);
		for(int n=k+1;n<list->count;++n) list->items[n-1]=list->items[n];
		--list->count;
		return 1;
	}
	return 0;
}

int _bbObjCompare(BBObj *o1,BBObj *o2) {
	return (o1 ? o1->fields : 0)!=(o2 ? o2->fields : 0);
}

BBObj *_bbObjNext(BBObj *obj) {
	do{
		obj=obj->next;
		if(!obj->type) return 0;
	}while(!obj->fields);
	return obj;
}

BBObj *_bbObjPrev(BBObj *obj) {
	do{
		obj=obj->prev;
		if(!obj->type) return 0;
	}while(!obj->fields);
	return obj;
}

BBObj *_bbObjFirst(BBObjType *type) {
	return _bbObjNext(&type->used);
}

BBObj *_bbObjLast(BBObjType *type) {
	return _bbObjPrev(&type->used);
}

void _bbObjInsBefore(BBObj *o1,BBObj *o2) {
	if(o1==o2) return;
	unlinkObj(o1);
	insertObj(o1,o2);
}

void _bbObjInsAfter(BBObj *o1,BBObj *o2) {
	if(o1==o2) return;
	unlinkObj(o1);
	insertObj(o1,o2->next);
}

int _bbObjEachFirst(BBObj **var,BBObjType *type) {
	_bbObjStore(var,_bbObjFirst(type));
	return *var!=0;
}

int _bbObjEachNext(BBObj **var) {
	_bbObjStore(var,_bbObjNext(*var));
	return *var!=0;
}

int _bbObjEachFirst2(BBObj **var,BBObjType *type) {
	*var=_bbObjFirst(type);
	return *var!=0;
}

int _bbObjEachNext2(BBObj **var) {
	*var=_bbObjNext(*var);
	return *var!=0;
}

BBStr *_bbObjToStr(BBObj *obj) {
	if(!obj || !obj->fields) return d_new BBStr("[NULL]");

	static BBObj *root;
	static int recurs_cnt;

	if(obj==root) return d_new BBStr("[ROOT]");
	if(recurs_cnt==8) return d_new BBStr("....");

	++recurs_cnt;
	BBObj *oldRoot=root;
	if(!root) root=obj;

	BBObjType *type=obj->type;
	BBField *fields=obj->fields;
	BBStr *s=d_new BBStr("["),*t;
	for(int k=0;k<type->fieldCnt;++k) {
		if(k) *s+=',';
		switch(type->fieldTypes[k]->type) {
		case BBTYPE_INT:
			t=_bbStrFromInt(fields[k].INT);*s+=*t;delete t;
			break;
		case BBTYPE_FLT:
			t=_bbStrFromFloat(fields[k].FLT);*s+=*t;delete t;
			break;
		case BBTYPE_STR:
			if(fields[k].STR) *s+='\"'+*fields[k].STR+'\"';
			else *s+="\"\"";
			break;
		case BBTYPE_OBJ:
			t=_bbObjToStr(fields[k].OBJ);*s+=*t;delete t;
			break;
		default:
			*s+="???";
		}
	}
	*s+=']';
	root=oldRoot;
	--recurs_cnt;
	return s;
}

int _bbObjToHandle(BBObj *obj) {
	if(!obj || !obj->fields) return 0;
	map<BBObj*,int>::const_iterator it=object_map.find(obj);
	if(it!=object_map.end()) return it->second;
	++next_handle;
	object_map[obj]=next_handle;
	handle_map[next_handle]=obj;
	return next_handle;
}

BBObj *_bbObjFromHandle(int handle,BBObjType *type) {
	map<int,BBObj*>::const_iterator it=handle_map.find(handle);
	if(it==handle_map.end()) return 0;
	BBObj *obj=it->second;
	return obj->type==type ? obj : 0;
}

void _bbNullObjEx() {
	RTEX("Object does not exist");
}

void _bbRestore(BBData *data) {
	dataPtr=data;
}

int _bbReadInt() {
	switch(dataPtr->fieldType) {
	case BBTYPE_END:RTEX("Out of data");return 0;
	case BBTYPE_INT:return dataPtr++->field.INT;
	case BBTYPE_FLT:return dataPtr++->field.FLT;
	case BBTYPE_CSTR:return atoi(dataPtr++->field.CSTR);
	default:RTEX("Bad data type");return 0;
	}
}

float _bbReadFloat() {
	switch(dataPtr->fieldType) {
	case BBTYPE_END:RTEX("Out of data");return 0;
	case BBTYPE_INT:return dataPtr++->field.INT;
	case BBTYPE_FLT:return dataPtr++->field.FLT;
	case BBTYPE_CSTR:return atof(dataPtr++->field.CSTR);
	default:RTEX("Bad data type");return 0;
	}
}

BBStr *_bbReadStr() {
	switch(dataPtr->fieldType) {
	case BBTYPE_END:RTEX("Out of data");return 0;
	case BBTYPE_INT:return d_new BBStr(itoa(dataPtr++->field.INT));
	case BBTYPE_FLT:return d_new BBStr(ftoa(dataPtr++->field.FLT));
	case BBTYPE_CSTR:return d_new BBStr(dataPtr++->field.CSTR);
	default:RTEX("Bad data type");return 0;
	}
}

float _bbFMod(float x,float y) {
	return fmod(x, y);
}

float _bbFPow(float x,float y) {
	return pow(x,y);
}

void bbRuntimeStats() {
	gx_runtime->debugLog(("Active strings :"+itoa(stringCnt)).c_str());
	gx_runtime->debugLog(("Active objects :"+itoa(objCnt)).c_str());
	gx_runtime->debugLog(("Unreleased objs:"+itoa(unrelObjCnt)).c_str());
	/*
	clog<<"Active strings:"<<stringCnt<<endl;
	clog<<"Active objects:"<<objCnt<<endl;
	clog<<"Unreleased Objects:"<<unrelObjCnt<<endl;
	for(BBStr *t=usedStrs.next;t!=&usedStrs;t=t->next) {
		clog<<"string@"<<(void*)t<<endl;
	}
	*/
}

bool basic_create() {
	next_handle=0;
//	memBlks.clear();
	handle_map.clear();
	object_map.clear();
	stringCnt=objCnt=unrelObjCnt=0;
	usedStrs.next=usedStrs.prev=&usedStrs;
	freeStrs.next=freeStrs.prev=&freeStrs;
	return true;
}

bool basic_destroy() {
	while(usedStrs.next!=&usedStrs) delete usedStrs.next;
//	while(memBlks.size()) bbFree(memBlks.back());
	handle_map.clear();
	object_map.clear();
	return true;
}

void basic_link(void (*rtSym)(const char *sym,void *pc)) {

	rtSym("_bbIntType",&_bbIntType);
	rtSym("_bbFltType",&_bbFltType);
	rtSym("_bbStrType",&_bbStrType);
	rtSym("_bbCStrType",&_bbCStrType);

	rtSym("_bbStrLoad",_bbStrLoad);
	rtSym("_bbStrRelease",_bbStrRelease);
	rtSym("_bbStrStore",_bbStrStore);
	rtSym("_bbStrCompare",_bbStrCompare);
	rtSym("_bbStrConcat",_bbStrConcat);
	rtSym("_bbStrToInt",_bbStrToInt);
	rtSym("_bbStrFromInt",_bbStrFromInt);
	rtSym("_bbStrToFloat",_bbStrToFloat);
	rtSym("_bbStrFromFloat",_bbStrFromFloat);
	rtSym("_bbStrConst",_bbStrConst);
	rtSym("_bbDimArray",_bbDimArray);
	rtSym("_bbUndimArray",_bbUndimArray);
	rtSym("_bbArrayBoundsEx",_bbArrayBoundsEx);
	rtSym("_bbVecAlloc",_bbVecAlloc);
	rtSym("_bbVecFree",_bbVecFree);
	rtSym("_bbVecBoundsEx",_bbVecBoundsEx);
	rtSym("_bbObjNew",_bbObjNew);
	rtSym("_bbListNew",_bbListNew);
	rtSym("_bbListRelease",_bbListRelease);
	rtSym("_bbListStore",_bbListStore);
	rtSym("_bbListCount",_bbListCount);
	rtSym("_bbListAt",_bbListAt);
	rtSym("_bbListAdd",_bbListAdd);
	rtSym("_bbListRemove",_bbListRemove);
	rtSym("_bbObjDelete",_bbObjDelete);
	rtSym("_bbObjDeleteEach",_bbObjDeleteEach);
	rtSym("_bbObjRelease",_bbObjRelease);
	rtSym("_bbObjStore",_bbObjStore);
	rtSym("_bbObjCompare",_bbObjCompare);
	rtSym("_bbObjNext",_bbObjNext);
	rtSym("_bbObjPrev",_bbObjPrev);
	rtSym("_bbObjFirst",_bbObjFirst);
	rtSym("_bbObjLast",_bbObjLast);
	rtSym("_bbObjInsBefore",_bbObjInsBefore);
	rtSym("_bbObjInsAfter",_bbObjInsAfter);
	rtSym("_bbObjEachFirst",_bbObjEachFirst);
	rtSym("_bbObjEachNext",_bbObjEachNext);
	rtSym("_bbObjEachFirst2",_bbObjEachFirst2);
	rtSym("_bbObjEachNext2",_bbObjEachNext2);
	rtSym("_bbObjToStr",_bbObjToStr);
	rtSym("_bbObjToHandle",_bbObjToHandle);
	rtSym("_bbObjFromHandle",_bbObjFromHandle);
	rtSym("_bbNullObjEx",_bbNullObjEx);
	rtSym("_bbRestore",_bbRestore);
	rtSym("_bbReadInt",_bbReadInt);
	rtSym("_bbReadFloat",_bbReadFloat);
	rtSym("_bbReadStr",_bbReadStr);
	rtSym("_bbFMod",_bbFMod);
	rtSym("_bbFPow",_bbFPow);
	rtSym("RuntimeStats",bbRuntimeStats);
}
