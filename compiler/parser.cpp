
#include "std.h"
#include <cstdlib>
#include <sstream>
#include "parser.h"

static const int TEXTLIMIT=1024*1024-1;

enum{
	STMTS_PROG,STMTS_BLOCK,STMTS_LINE
};

static bool isTerm( int c ){ return c==':' || c=='\n'; }

static bool isSourceWordChar( char c ){
	return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='_';
}

static string sourceWord( const string &line,size_t &pos ){
	while( pos<line.size() && (line[pos]==' ' || line[pos]=='\t') ) ++pos;
	size_t start=pos;
	while( pos<line.size() && isSourceWordChar(line[pos]) ) ++pos;
	return line.substr(start,pos-start);
}

static void collectForwardStructNames( const string &source,set<string> &names,set<string> &visited ){
	char fullPath[MAX_PATH],*filePart=0;
	if( !GetFullPathNameA(source.c_str(),MAX_PATH,fullPath,&filePart) ) return;
	string path=tolower(fullPath);
	if( !visited.insert(path).second ) return;

	ifstream input(path.c_str());
	if( !input.good() ) return;
	string line;
	while( getline(input,line) ){
		size_t pos=0;
		string keyword=tolower(sourceWord(line,pos));
		if( keyword=="type" || keyword=="class" ){
			string name=sourceWord(line,pos);
			if( name.size() ) names.insert(tolower(name));
		}else if( keyword=="include" || keyword=="import" ){
			size_t quote=line.find('"',pos);
			if( quote==string::npos ) continue;
			size_t endQuote=line.find('"',quote+1);
			if( endQuote==string::npos ) continue;
			collectForwardStructNames(line.substr(quote+1,endQuote-quote-1),names,visited);
		}
	}
}

Parser::Parser( Toker &t ):toker(&t),main_toker(&t){
}

ProgNode *Parser::parse(const string &main, bool debug){

	incfile=main;
	set<string> scannedFiles;
	collectForwardStructNames(main,forwardStructNames,scannedFiles);

	consts=d_new DeclSeqNode();
	structs=d_new DeclSeqNode();
	funcs=d_new DeclSeqNode();
	datas=d_new DeclSeqNode();
	StmtSeqNode *stmts=0;

	try{
		stmts=parseStmtSeq(STMTS_PROG, debug);
		if( toker->curr()!=EOF ) exp( "end-of-file" );
	}catch( Ex ){
		delete stmts;delete datas;delete funcs;delete structs;delete consts;
		throw;
	}

	return d_new ProgNode( consts,structs,funcs,datas,stmts );
}

void Parser::ex( const string &s ){
	throw Ex( s,toker->pos(),incfile );
}

void Parser::exp( const string &s ){
	switch( toker->curr() ){
	case NEXT:ex( "'Next' without 'For'" );
	case WEND:ex( "'Wend' without 'While'" );
	case ELSE:case ELSEIF:ex( "'Else' without 'If'" );
	case ENDIF:ex( "'Endif' without 'If'" );
	case ENDFUNCTION:ex( "'End Function' without 'Function'" );
	case UNTIL:ex( "'Until' without 'Repeat'" );
	case FOREVER:ex( "'Forever' without 'Repeat'" );
	case CASE:ex( "'Case' without 'Select'" );
	case ENDSELECT:ex( "'End Select' without 'Select'" );
	}
	ex( "Expecting "+s );
}

string Parser::parseIdent(){
	if( toker->curr()!=IDENT ) exp( "identifier" );
	string t=toker->text();
	toker->next();
	if( t=="this" ) t="self";
	return t;
}

string Parser::qualifyName( const string &ident ) const{
	string name=ident;
	for( int k=0;k<name.size();++k ) if( name[k]=='.' ) name[k]='_';
	if( ident.find('.')==string::npos && namespacePrefix.size() ) name=namespacePrefix+name;
	return name;
}

void Parser::parseChar( int c ){
	if( toker->curr()!=c ) exp( string( "'" )+char(c)+string( "'" ) );
	toker->next();
}

StmtSeqNode *Parser::parseStmtSeq( int scope, bool debug ){
	a_ptr<StmtSeqNode> stmts( d_new StmtSeqNode( incfile ) );
	parseStmtSeq( stmts,scope, debug );
	return stmts.release();
}

void Parser::parseStmtSeq( StmtSeqNode *stmts, int scope, bool debug ){

	for(;;){
		while( toker->curr()==':' || (scope!=STMTS_LINE && toker->curr()=='\n') ) toker->next();
		if( scope==STMTS_PROG && toker->curr()==ENDNAMESPACE ) return;
		StmtNode *result=0;

		int pos=toker->pos();
		
		switch( toker->curr() ){
		case INCLUDE:case IMPORT:
			{
				if( toker->next()!=STRINGCONST ) exp( "include filename" );
				string inc=toker->text();toker->next();
				inc=inc.substr( 1,inc.size()-2 );

				//WIN32 KLUDGE//
				char buff[MAX_PATH],*p;
				if( GetFullPathName( inc.c_str(),MAX_PATH,buff,&p ) ) inc=buff;
				inc=tolower(inc);

				if( included.find( inc )!=included.end() ) break;

				ifstream i_stream( inc.c_str() );
				if( !i_stream.good() ) ex( "Unable to open include file" );

				Toker i_toker( i_stream );

				string t_inc=incfile;incfile=inc;
				Toker *t_toker=toker;toker=&i_toker;

				included.insert( incfile );

				a_ptr<StmtSeqNode> ss( parseStmtSeq( scope, debug ) );
				if( toker->curr()!=EOF ) exp( "end-of-file" );

				result=d_new IncludeNode( incfile,ss.release() );

				toker=t_toker;
				incfile=t_inc;
			}
			break;
		case IDENT:
			{
			bool indexedMemberCall=false;
			if( toker->lookAhead(1)=='[' ){
				int depth=0,k=1;
				for( ;k<256;++k ){
					int c=toker->lookAhead(k);
					if( c==EOF || isTerm(c) ) break;
					if( c=='[' ) ++depth;
					else if( c==']' && --depth==0 ) break;
				}
				indexedMemberCall=depth==0 && toker->lookAhead(k+1)=='.' &&
					toker->lookAhead(k+2)==IDENT && toker->lookAhead(k+3)=='(';
			}
			if( (toker->lookAhead(1)=='.' && toker->lookAhead(3)=='(') || indexedMemberCall ){
				ExprNode *callExpr=parseExpr(false);
				if( !isTerm(toker->curr()) ) exp("end-of-line");
				result=d_new ExprStmtNode(callExpr);
				break;
			}
			if( toker->lookAhead(1)=='.' && toker->lookAhead(3)=='=' ){
				a_ptr<VarNode> var( parseVar() );
				if( toker->curr()!='=' ) exp( "variable assignment" );
				toker->next();
				ExprNode *expr=parseExpr( false );
				result=d_new AssNode( var.release(),expr );
				break;
			}
				string ident=parseIdent();
				string tag=parseExprTypeTag(ident);
				if( arrayDecls.find(ident)==arrayDecls.end() && arrayDecls.find(qualifyName(ident))==arrayDecls.end()
					&& toker->curr()!='=' && toker->curr()!='\\' && toker->curr()!='[' ){
					//must be a function
					ExprSeqNode *exprs;
					if( toker->curr()=='(' ){
						//ugly lookahead for optional '()' around statement params
						int nest=1,k;
						for( k=1;;++k ){
							int c=toker->lookAhead( k );
							if( isTerm( c ) ) ex( "Mismatched brackets" );
							else if( c=='(' ) ++nest;
							else if( c==')' && !--nest ) break;
						}
						if( isTerm( toker->lookAhead( ++k ) ) ){
							toker->next();
							exprs=parseExprSeq();
							if( toker->curr()!=')' ) exp( "')'" );
							toker->next();
						}else exprs=parseExprSeq();
					}else exprs=parseExprSeq();
					if ((ident != "debuglog" && ident != "stop") || debug) {
						CallNode* call = d_new CallNode(qualifyName(ident), tag, exprs);
						result = d_new ExprStmtNode(call);
					} else { result = 0; }
				}else{
					//must be a var
					a_ptr<VarNode> var( parseVar( ident,tag ) );
					if( toker->curr()!='=' ) exp( "variable assignment" );
					toker->next();ExprNode *expr=parseExpr( false );
					result=d_new AssNode( var.release(),expr );
				}
			}
			break;
		case IF:
			{
				toker->next(); result = parseIf(debug);
				if( toker->curr()==ENDIF ) toker->next();
			}
			break;
		case WHILE:
			{
				toker->next();
				a_ptr<ExprNode> expr( parseExpr( false ) );
				a_ptr<StmtSeqNode> stmts(parseStmtSeq(STMTS_BLOCK, debug));
				int pos=toker->pos();
				if( toker->curr()!=WEND ) exp( "'Wend'" );
				toker->next();
				result=d_new WhileNode( expr.release(),stmts.release(),pos );
			}
			break;
		case REPEAT:
			{
				toker->next();ExprNode *expr=0;
				a_ptr<StmtSeqNode> stmts(parseStmtSeq(STMTS_BLOCK, debug));
				int curr=toker->curr();
				int pos=toker->pos();
				if( curr!=UNTIL && curr!=FOREVER ) exp( "'Until' or 'Forever'" );
				toker->next();if( curr==UNTIL ) expr=parseExpr( false );
				result=d_new RepeatNode( stmts.release(),expr,pos );
			}
			break;
		case SELECT:
			{
				toker->next();ExprNode *expr=parseExpr( false );
				a_ptr<SelectNode> selNode( d_new SelectNode( expr ) );
				for(;;){
					while( isTerm( toker->curr() ) ) toker->next();
					if( toker->curr()==CASE ){
						toker->next();
						a_ptr<ExprSeqNode> exprs( parseExprSeq() );
						if( !exprs->size() ) exp( "expression sequence" );
						a_ptr<StmtSeqNode> stmts(parseStmtSeq(STMTS_BLOCK, debug));
						selNode->push_back( d_new CaseNode( exprs.release(),stmts.release() ) );
						continue;
					}else if( toker->curr()==DEFAULT ){
						toker->next();
						a_ptr<StmtSeqNode> stmts(parseStmtSeq(STMTS_BLOCK, debug));
						if( toker->curr()!=ENDSELECT ) exp( "'End Select'" );
						selNode->defStmts=stmts.release();
						break;
					}else if( toker->curr()==ENDSELECT ){
						break;
					}
					exp( "'Case', 'Default' or 'End Select'" );
				}
				toker->next();
				result=selNode.release();
			}
			break;
		case FOR:
			{
				toker->next();
				if( toker->curr()==EACH ){
					toker->next();
					a_ptr<VarNode> var(parseVar());
					if( toker->curr()!=BBIN ) exp("'In'");
					toker->next();
					a_ptr<ExprNode> listExpr(parseExpr(false));
					a_ptr<StmtSeqNode> body(parseStmtSeq(STMTS_BLOCK,debug));
					int endPos=toker->pos();
					if( toker->curr()!=NEXT ) exp("'Next'");
					toker->next();
					result=d_new ListForEachNode(var.release(),listExpr.release(),body.release(),endPos);
					break;
				}
				a_ptr<VarNode> var;
				a_ptr<StmtSeqNode> stmts;
				var=parseVar();
				if( toker->curr()!='=' ) exp( "variable assignment" );
				if( toker->next()==EACH ){
					toker->next();
					string ident=parseIdent();
					stmts = parseStmtSeq(STMTS_BLOCK, debug);
					int pos=toker->pos();
					if( toker->curr()!=NEXT ) exp( "'Next'" );
					toker->next();
					result=d_new ForEachNode( var.release(),ident,stmts.release(),pos );
				}else{
					a_ptr<ExprNode> from,to,step;
					from=parseExpr( false );
					if( toker->curr()!=TO ) exp( "'TO'" );
					toker->next();to=parseExpr( false );
					//step...
					if( toker->curr()==STEP ){
						toker->next();step=parseExpr( false );
					}else step=d_new IntConstNode( 1 );
					stmts = parseStmtSeq(STMTS_BLOCK, debug);
					int pos=toker->pos();
					if( toker->curr()!=NEXT ) exp( "'Next'" );
					toker->next();
					result=d_new ForNode( var.release(),from.release(),to.release(),step.release(),stmts.release(),pos );
				}
			}
			break;
		case EXIT:
			{
				toker->next();result=d_new ExitNode();
			}
			break;
		case GOTO:
			{
				toker->next();string t=parseIdent();result=d_new GotoNode( t );
			}
			break;
		case GOSUB:
			{
				toker->next();string t=parseIdent();result=d_new GosubNode( t );
			}
			break;
		case RETURN:
			{
				toker->next();result=d_new ReturnNode( parseExpr( true ) );
			}
			break;
		case BBDELETE:
			{
				if( toker->next()==EACH ){
					toker->next();string t=parseIdent();
					result=d_new DeleteEachNode( t );
				}else{
					ExprNode *expr=parseExpr( false );
					result=d_new DeleteNode( expr );
				}
			}
			break;
		case INSERT:
			{
				toker->next();
				a_ptr<ExprNode> expr1( parseExpr( false ) );
				if( toker->curr()!=BEFORE && toker->curr()!=AFTER ) exp( "'Before' or 'After'" );
				bool before=toker->curr()==BEFORE;toker->next();
				a_ptr<ExprNode> expr2( parseExpr( false ) );
				result=d_new InsertNode( expr1.release(),expr2.release(),before );
			}
			break;
		case READ:
			do{
				toker->next();VarNode *var=parseVar();
				StmtNode *stmt=d_new ReadNode( var );
				stmt->pos=pos;pos=toker->pos();
				stmts->push_back( stmt );
			}while( toker->curr()==',' );
			break;
		case RESTORE:
			if( toker->next()==IDENT ){
				result=d_new RestoreNode( toker->text() );toker->next();
			}else result=d_new RestoreNode( "" );
			break;
		case DATA:
			if( scope!=STMTS_PROG ) ex( "'Data' can only appear in main program" );
			do{
				toker->next();
				ExprNode *expr=parseExpr( false );
				datas->push_back( d_new DataDeclNode( expr ) );
			}while( toker->curr()==',' );
			break;
		case TYPE:
			if( scope!=STMTS_PROG ) ex( "'Type' can only appear in main program" );
			toker->next();structs->push_back( parseStructDecl(false) );
			break;
		case CLASS:
			if( scope!=STMTS_PROG ) ex( "'Class' can only appear in main program" );
			toker->next();structs->push_back( parseStructDecl(true) );
			break;
		case BBCONST:
			if( scope!=STMTS_PROG ) ex( "'Const' can only appear in main program" );
			do{
				toker->next();consts->push_back( parseVarDecl( DECL_GLOBAL,true ) );
			}while( toker->curr()==',' );
			break;
		case FUNCTION:
			if( scope!=STMTS_PROG ) ex( "'Function' can only appear in main program" );
			toker->next(); funcs->push_back(parseFuncDecl(debug));
			break;
		case NAMESPACE:
			{
				if( scope!=STMTS_PROG ) ex("'Namespace' can only appear at program scope");
				toker->next();
				string name=parseIdent();
				string oldPrefix=namespacePrefix;
				string qualified=qualifyName(name);
				namespaceNames.insert(qualified);
				namespacePrefix=qualified+"_";
				while( toker->curr()=='\n' ) toker->next();
				parseStmtSeq(stmts,STMTS_PROG,debug);
				if( toker->curr()!=ENDNAMESPACE ) exp("'End Namespace'");
				toker->next();
				namespacePrefix=oldPrefix;
			}
			break;
		case ENUM:
			if( scope!=STMTS_PROG ) ex("'Enum' can only appear at program scope");
			parseEnumDecl();
			break;
		case DIM:
			do{
				toker->next();
				StmtNode *stmt=parseArrayDecl();
				stmt->pos=pos;pos=toker->pos();
				stmts->push_back( stmt );
			}while( toker->curr()==',' );
			break;
		case LOCAL:
			do{
				toker->next();
				DeclNode *d=parseVarDecl( DECL_LOCAL,false );
				StmtNode *stmt=d_new DeclStmtNode( d );
				stmt->pos=pos;pos=toker->pos();
				stmts->push_back( stmt );
			}while( toker->curr()==',' );
			break;
		case BBINT:case BBFLOAT:case BBSTR:case BBBOOL:case BBVAR:
			{
				int typeToken=toker->curr();
				toker->next();
				string tag=typeToken==BBFLOAT ? "#" : typeToken==BBSTR ? "$" :
					(typeToken==BBBOOL || typeToken==BBINT) ? "%" : "?";
				do{
					string ident=parseIdent();
					ExprNode *expr=0;
					if( toker->curr()=='=' ){ toker->next();expr=parseExpr(false); }
					DeclNode *d=d_new VarDeclNode(ident,tag,DECL_LOCAL,false,expr);
					d->pos=pos;d->file=incfile;
					StmtNode *stmt=d_new DeclStmtNode(d);
					stmt->pos=pos;pos=toker->pos();
					stmts->push_back(stmt);
					if( typeToken==BBVAR && !expr ) ex("'var' declaration requires an initializer");
				}while( toker->curr()==',' );
			}
			break;
		case GLOBAL:
			if( scope!=STMTS_PROG ) ex( "'Global' can only appear in main program" );
			do{
				toker->next();
				DeclNode *d=parseVarDecl( DECL_GLOBAL,false );
				StmtNode *stmt=d_new DeclStmtNode( d );
				stmt->pos=pos;pos=toker->pos();
				stmts->push_back( stmt );
			}while( toker->curr()==',' );
			break;
		case '.':
			{
				toker->next();string t=parseIdent();
				result=d_new LabelNode( t,datas->size() );
			}
			break;
		default:
			return;
		}

		if( result ){
			result->pos=pos;
			stmts->push_back( result );
		}
	}
}

string Parser::parseTypeTag(){
	if( toker->curr()==':' ){
		toker->next();
		if( toker->curr()==IDENT ){
			string name=parseIdent();
			while( toker->curr()=='.' && toker->lookAhead(1)==IDENT ){
				toker->next();name+="."+parseIdent();
			}
			return name;
		}
		int typeToken=toker->curr();
		toker->next();
		switch( typeToken ){
		case BBINT:return "%";
		case BBFLOAT:return "#";
		case BBSTR:return "$";
		case BBBOOL:return "%";
		case BBVAR:return "?";
		default:ex( "type name (int, float, string, bool, or var)" );
		}
	}
	switch( toker->curr() ){
	case '%':toker->next();return "%";
	case '#':toker->next();return "#";
	case '$':toker->next();return "$";
	case '@':toker->next();return "@";
	case '.':{
		toker->next();string name=parseIdent();
		while( toker->curr()=='.' && toker->lookAhead(1)==IDENT ){
			toker->next();name+="."+parseIdent();
		}
		return name;
	}
	}
	return "";
}

bool Parser::isStructTypeName(const string &ident) const{
	string qualified=qualifyName(ident);
	if( forwardStructNames.find(tolower(qualified))!=forwardStructNames.end() ||
		forwardStructNames.find(tolower(ident))!=forwardStructNames.end() ) return true;
	for( vector<DeclNode*>::const_iterator i=structs->decls.begin();i!=structs->decls.end();++i ){
		StructDeclNode *decl=static_cast<StructDeclNode*>(*i);
		if( decl->ident==qualified || decl->ident==ident ) return true;
	}
	return false;
}

string Parser::parseExprTypeTag(const string &ident){
	if( toker->curr()==':' ){
		int typeToken=toker->lookAhead(1);
		if( typeToken==IDENT ){
			string name=toker->textAhead(1);
			if( enumNames.find(ident)!=enumNames.end() || !isStructTypeName(name) ) return "";
			toker->next();toker->next();
			return qualifyName(name);
		}
		if( typeToken!=BBINT && typeToken!=BBFLOAT && typeToken!=BBSTR && typeToken!=BBBOOL && typeToken!=BBVAR ) return "";
		toker->next();toker->next();
		switch( typeToken ){
		case BBINT:return "%";
		case BBFLOAT:return "#";
		case BBSTR:return "$";
		case BBBOOL:return "%";
		case BBVAR:return "?";
		default:return "";
		}
	}
	if( toker->curr()=='.' && toker->lookAhead(1)==IDENT && toker->lookAhead(2)!='(' &&
		enumNames.find(ident)==enumNames.end() && isStructTypeName(toker->textAhead(1)) ){
		toker->next();
		return qualifyName(parseIdent());
	}
	switch( toker->curr() ){
	case '%':toker->next();return "%";
	case '#':toker->next();return "#";
	case '$':toker->next();return "$";
	case '@':toker->next();return "@";
	}
	return "";
}

VarNode *Parser::parseVar(){
	string ident=parseIdent();
	string tag=parseExprTypeTag(ident);
	return parseVar( ident,tag );
}

VarNode *Parser::parseVar( const string &ident,const string &tag ){
	a_ptr<VarNode> var;
	string name=ident;
	if( arrayDecls.find(name)==arrayDecls.end() && arrayDecls.find(qualifyName(name))!=arrayDecls.end() ) name=qualifyName(name);
	if( toker->curr()=='(' ){
		toker->next();
		a_ptr<ExprSeqNode> exprs( parseExprSeq() );
		if( toker->curr()!=')' ) exp( "')'" );
		toker->next();
		var=d_new ArrayVarNode( name,tag,exprs.release() );
	}else var=d_new IdentVarNode( ident,tag,namespacePrefix );

	for(;;){
		if( toker->curr()=='\\' || toker->curr()=='.' ){
			if( toker->curr()=='.' && toker->lookAhead(1)==IDENT && toker->lookAhead(2)=='(' ) break;
			toker->next();
			string ident=parseIdent();
			string tag=parseExprTypeTag(ident);
			ExprNode *expr=d_new VarExprNode( var.release() );
			var=d_new FieldVarNode( expr,ident,tag );
		}else if( toker->curr()=='[' ){
			toker->next();
			a_ptr<ExprSeqNode> exprs( parseExprSeq() );
			if( exprs->exprs.size()!=1 || toker->curr()!=']' ) exp( "']'" );
			toker->next();
			ExprNode *expr=d_new VarExprNode( var.release() );
			var=d_new VectorVarNode( expr,exprs.release() );
		}else{
			break;
		}
	}
	return var.release();
}

DeclNode *Parser::parseVarDecl( int kind,bool constant ){
	int pos=toker->pos();
	string ident=parseIdent();
	if( kind==DECL_GLOBAL ) ident=qualifyName(ident);
	string tag=parseTypeTag();
	if( tag.size() && tag!="%" && tag!="#" && tag!="$" && tag!="@" && tag!="?" ) tag=qualifyName(tag);
	if( kind==DECL_FIELD && tag.empty() ) tag="?";
	DeclNode *d;
	if( toker->curr()=='[' ){
		if( constant ) ex( "Blitz arrays may not be constant" );
		toker->next();
		a_ptr<ExprSeqNode> exprs( parseExprSeq() );
		if( exprs->size()!=1 || toker->curr()!=']' ) exp( "']'" );
		toker->next();
		d=d_new VectorDeclNode( ident,tag,exprs.release(),kind );
	}else{
		ExprNode *expr=0;
		if( toker->curr()=='=' ){
			toker->next();expr=parseExpr( false );
		}else if( constant ) ex( "Constants must be initialized" );
		d=d_new VarDeclNode( ident,tag,kind,constant,expr );
	}
	d->pos=pos;d->file=incfile;
	return d;
}

DimNode *Parser::parseArrayDecl(){
	int pos=toker->pos();
	string ident=qualifyName(parseIdent());
	string tag=parseTypeTag();
	if( tag.size() && tag!="%" && tag!="#" && tag!="$" && tag!="@" && tag!="?" ) tag=qualifyName(tag);
	if( toker->curr()!='(' ) exp( "'('" );
	toker->next();a_ptr<ExprSeqNode> exprs( parseExprSeq() );
	if( toker->curr()!=')' ) exp( "')'" );
	if( !exprs->size() ) ex( "can't have a 0 dimensional array" );
	toker->next();
	DimNode *d=d_new DimNode( ident,tag,exprs.release() );
	arrayDecls[ident]=d;
	d->pos=pos;
	return d;
}

DeclNode *Parser::parseFuncDecl(bool debug){
	int pos=toker->pos();
	string ident=qualifyName(parseIdent());
	string tag=parseTypeTag();
	if( tag.size() && tag!="%" && tag!="#" && tag!="$" && tag!="@" && tag!="?" ) tag=qualifyName(tag);
	if( toker->curr()!='(' ) exp( "'('" );
	a_ptr<DeclSeqNode> params( d_new DeclSeqNode() );
	if( toker->next()!=')' ){
		for(;;){
			params->push_back( parseVarDecl( DECL_PARAM,false ) );
			if( toker->curr()!=',' ) break;
			toker->next();
		}
		if( toker->curr()!=')' ) exp( "')'" );
	}
	toker->next();
	a_ptr<StmtSeqNode> stmts(parseStmtSeq(STMTS_BLOCK, debug));
	if( toker->curr()!=ENDFUNCTION ) exp( "'End Function'" );
	StmtNode *ret=d_new ReturnNode(0);ret->pos=toker->pos();
	stmts->push_back( ret );toker->next();
	DeclNode *d=d_new FuncDeclNode( ident,tag,params.release(),stmts.release() );
	d->pos=pos;d->file=incfile;
	return d;
}

DeclNode *Parser::parseStructDecl(bool modernClass){
	int pos=toker->pos();
	string ident=qualifyName(parseIdent());
	while( toker->curr()=='\n' ) toker->next();
	a_ptr<DeclSeqNode> fields( d_new DeclSeqNode() );
	for(;;){
		if( toker->curr()==FIELD ){
			do{
				toker->next();
				fields->push_back( parseVarDecl( DECL_FIELD,false ) );
			}while( toker->curr()==',' );
		}else if( modernClass && toker->curr()==METHOD ){
			toker->next();funcs->push_back(parseMethodDecl(ident,false));
		}else break;
		while( toker->curr()=='\n' ) toker->next();
	}
	if( toker->curr()!=(modernClass?ENDCLASS:ENDTYPE) ) exp( "'Field', 'Method', or matching end keyword" );
	toker->next();
	DeclNode *d=d_new StructDeclNode( ident,fields.release() );
	d->pos=pos;d->file=incfile;
	return d;
}

DeclNode *Parser::parseMethodDecl(const string &owner,bool debug){
	int pos=toker->pos();
	string method;
	if(toker->curr()==BBNEW){ method="New";toker->next(); }
	else method=parseIdent();
	string tag=parseTypeTag();
	if( tag.size() && tag!="%" && tag!="#" && tag!="$" && tag!="@" && tag!="?" ) tag=qualifyName(tag);
	if( toker->curr()!='(' ) exp( "'('" );
	a_ptr<DeclSeqNode> params(d_new DeclSeqNode());
	params->push_back(d_new VarDeclNode("self",owner,DECL_PARAM,false,0));
	if( toker->next()!=')'){
		for(;;){
			params->push_back(parseVarDecl(DECL_PARAM,false));
			if(toker->curr()!=',') break;
			toker->next();
		}
		if(toker->curr()!=')') exp("')'");
	}
	toker->next();
	a_ptr<StmtSeqNode> stmts(parseStmtSeq(STMTS_BLOCK,debug));
	if(toker->curr()!=ENDMETHOD) exp("'End Method'");
	StmtNode *ret=d_new ReturnNode(0);ret->pos=toker->pos();stmts->push_back(ret);toker->next();
	DeclNode *d=d_new FuncDeclNode(owner+"_"+method,tag,params.release(),stmts.release());
	d->pos=pos;d->file=incfile;
	return d;
}

IfNode* Parser::parseIf(bool debug) {
	a_ptr<ExprNode> expr;
	a_ptr<StmtSeqNode> stmts,elseOpt;

	expr=parseExpr( false );
	if( toker->curr()==THEN ) toker->next();

	bool blkif=isTerm( toker->curr() );
	stmts = parseStmtSeq(blkif ? STMTS_BLOCK : STMTS_LINE, debug);

	if( toker->curr()==ELSEIF ){
		int pos=toker->pos();
		toker->next();
		IfNode *ifnode=parseIf(debug);
		ifnode->pos=pos;
		elseOpt=d_new StmtSeqNode( incfile );
		elseOpt->push_back( ifnode );
	}else if( toker->curr()==ELSE ){
		toker->next();
		elseOpt=parseStmtSeq( blkif ? STMTS_BLOCK : STMTS_LINE, debug );
	}
	if( blkif ){
		if( toker->curr()!=ENDIF ) exp( "'EndIf'" );
	}else if( toker->curr()!='\n' ) exp( "end-of-line" );

	return d_new IfNode( expr.release(),stmts.release(),elseOpt.release() );
}

ExprSeqNode *Parser::parseExprSeq(){
	a_ptr<ExprSeqNode> exprs( d_new ExprSeqNode() );
	bool opt=true;
	while( ExprNode *e=parseExpr( opt ) ){
		exprs->push_back( e );
		if( toker->curr()!=',' ) break;
		toker->next();opt=false;
	}
	return exprs.release();
}

void Parser::parseEnumDecl(){
	toker->next();
	string ident=qualifyName(parseIdent());
	while( toker->curr()=='\n' ) toker->next();
	parseChar('{');
	int value=0;
	for(;;){
		while( toker->curr()=='\n' ) toker->next();
		if( toker->curr()=='}' ) break;
		string member=parseIdent();
		if( toker->curr()=='=' ){
			toker->next();
			bool negative=false;
			if( toker->curr()=='-' ){ negative=true;toker->next(); }
			if( toker->curr()!=INTCONST ) exp("integer enum value");
			value=atoi(toker->text().c_str());
			if( negative ) value=-value;
			toker->next();
		}
		string enumValue=ident+"_"+member;
		consts->push_back(d_new VarDeclNode(enumValue,"%",DECL_GLOBAL,true,d_new IntConstNode(value)));
		++value;
		if( toker->curr()==',' ) toker->next();
		else if( toker->curr()!='}' && toker->curr()!='\n' ) exp("',' or '}'");
	}
	parseChar('}');
	while( toker->curr()=='\n' ) toker->next();
	enumNames.insert(ident);
	int look=toker->curr();
	if( look==ENDENUM ) toker->next();
}

ExprNode *Parser::parseInterpolatedString( const string &token ){
	string body=token.size()>=3 ? token.substr(2,token.size()-3) : string();
	a_ptr<ExprNode> result;
	string literal;
	for( int k=0;k<body.size(); ){
		if( body[k]=='{' && k+1<body.size() && body[k+1]=='{' ){
			literal+='{';k+=2;continue;
		}
		if( body[k]=='}' && k+1<body.size() && body[k+1]=='}' ){
			literal+='}';k+=2;continue;
		}
		if( body[k]!='{' ){
			literal+=body[k++];continue;
		}
		if( literal.size() ){
			ExprNode *part=d_new StringConstNode(literal);
			result=result ? static_cast<ExprNode*>(d_new ArithExprNode('+',result.release(),part)) : part;
			literal.clear();
		}
		int begin=++k,depth=1;
		while( k<body.size() && depth ){
			if( body[k]=='{' ) ++depth;
			else if( body[k]=='}' ) --depth;
			if( depth ) ++k;
		}
		if( depth ) ex("Unclosed interpolation expression");
		string source=body.substr(begin,k-begin);
		++k;
		istringstream input(source);
		Toker fragment(input);
		Toker *old=toker;toker=&fragment;
		ExprNode *value=0;
		try{
			value=parseExpr(false);
			while( toker->curr()=='\n' ) toker->next();
			if( toker->curr()!=EOF ) exp("end of interpolation expression");
		}catch(...){ toker=old;throw; }
		toker=old;
		value=d_new CastNode(value,Type::string_type);
		result=result ? static_cast<ExprNode*>(d_new ArithExprNode('+',result.release(),value)) : value;
	}
	if( literal.size() ){
		ExprNode *part=d_new StringConstNode(literal);
		result=result ? static_cast<ExprNode*>(d_new ArithExprNode('+',result.release(),part)) : part;
	}
	if( !result ) result=d_new StringConstNode("");
	return result.release();
}

ExprNode *Parser::parseExpr( bool opt ){
	if( toker->curr()==NOT ){
		toker->next();
		ExprNode *expr=parseExpr1( false );
		return d_new RelExprNode( '=',expr,d_new IntConstNode( 0 ) );
	}
	return parseExpr1( opt );
}

ExprNode *Parser::parseExpr1( bool opt ){

	a_ptr<ExprNode> lhs(parseExpr1AND(opt));
	if (!lhs) return 0;
	for (;;) {
		int c = toker->curr();
		if (c != OR && c != LOR && c != XOR) return lhs.release();
		toker->next(); ExprNode* rhs = parseExpr1AND(false);
		lhs = d_new BinExprNode(c, lhs.release(), rhs);
	}
}

ExprNode* Parser::parseExpr1AND(bool opt) {

	a_ptr<ExprNode> lhs( parseExpr2( opt ) );
	if( !lhs ) return 0;
	for(;;){
		int c=toker->curr();
		if (c != AND) return lhs.release();
		toker->next();ExprNode *rhs=parseExpr2( false );
		lhs=d_new BinExprNode( c,lhs.release(),rhs );
	}
}

ExprNode *Parser::parseExpr2( bool opt ){

	a_ptr<ExprNode> lhs( parseExpr3( opt ) );
	if( !lhs ) return 0;
	for(;;){
		int c=toker->curr();
		if( c!='<' && c!='>' && c!='=' && c!=LE && c!=GE && c!=NE ) return lhs.release();
		toker->next();ExprNode *rhs=parseExpr3( false );
		lhs=d_new RelExprNode( c,lhs.release(),rhs );
	}
}

ExprNode *Parser::parseExpr3( bool opt ){

	a_ptr<ExprNode> lhs( parseExpr4( opt ) );
	if( !lhs ) return 0;
	for(;;){
		int c=toker->curr();
		if( c!='+' && c!='-' ) return lhs.release();
		toker->next();ExprNode *rhs=parseExpr4( false );
		lhs=d_new ArithExprNode( c,lhs.release(),rhs );
	}
}

ExprNode *Parser::parseExpr4( bool opt ){
	a_ptr<ExprNode> lhs( parseExpr5( opt ) );
	if( !lhs ) return 0;
	for(;;){
		int c=toker->curr();
		if( c!=SHL && c!=SHR && c!=SAR ) return lhs.release();
		toker->next();ExprNode *rhs=parseExpr5( false );
		lhs=d_new BinExprNode( c,lhs.release(),rhs );
	}
}

ExprNode *Parser::parseExpr5( bool opt ){

	a_ptr<ExprNode> lhs( parseExpr6( opt ) );
	if( !lhs ) return 0;
	for(;;){
		int c=toker->curr();
		if( c!='*' && c!='/' && c!=MOD ) return lhs.release();
		toker->next();ExprNode *rhs=parseExpr6( false );
		lhs=d_new ArithExprNode( c,lhs.release(),rhs );
	}
}

ExprNode *Parser::parseExpr6( bool opt ){

	a_ptr<ExprNode> lhs( parseUniExpr( opt ) );
	if( !lhs ) return 0;
	for(;;){
		int c=toker->curr();
		if( c!='^' ) return lhs.release();
		toker->next();ExprNode *rhs=parseUniExpr( false );
		lhs=d_new ArithExprNode( c,lhs.release(),rhs );
	}
}

ExprNode *Parser::parseUniExpr( bool opt ){

	ExprNode *result=0;
	string t;

	int c=toker->curr();
	switch( c ){
	case BBINT:
		if( toker->next()=='%' ) toker->next();
		result=parseUniExpr( false );
		result=d_new CastNode( result,Type::int_type );
		break;
	case BBFLOAT:
		if( toker->next()=='#' ) toker->next();
		result=parseUniExpr( false );
		result=d_new CastNode( result,Type::float_type );
		break;
	case BBSTR:
		if( toker->next()=='$' ) toker->next();
		result=parseUniExpr( false );
		result=d_new CastNode( result,Type::string_type );
		break;
	case OBJECT:
		if( toker->next()=='.' ) toker->next();
		t=parseIdent();
		result=parseUniExpr( false );
		result=d_new ObjectCastNode( result,t );
		break;
	case BBHANDLE:
		toker->next();
		result=parseUniExpr( false );
		result=d_new ObjectHandleNode( result );
		break;
	case BEFORE:
		toker->next();
		result=parseUniExpr( false );
		result=d_new BeforeNode( result );
		break;
	case AFTER:
		toker->next();
		result=parseUniExpr( false );
		result=d_new AfterNode( result );
		break;
	case '+':case '-':case '~':case ABS:case SGN:case POWTWO:
		toker->next();
		result=parseUniExpr( false );
		if( c=='~' ){
			result=d_new BinExprNode( XOR,result,d_new IntConstNode( -1 ) );
		}else{
			result=d_new UniExprNode( c,result );
		}
		break;
	default:
		result=parsePrimary( opt );
	}
	return result;
}

ExprNode *Parser::parsePrimary( bool opt ){

	a_ptr<ExprNode> expr;
	string t,ident,tag;
	ExprNode *result=0;
	int n,k;

	switch( toker->curr() ){
	case '(':
		toker->next();
		expr=parseExpr( false );
		if( toker->curr()!=')' ) exp( "')'" );
		toker->next();
		result=expr.release();
		break;
	case BBNEW:
		toker->next();t=parseIdent();
		while( toker->curr()=='.' && toker->lookAhead(1)==IDENT ){
			toker->next();t+="."+parseIdent();
		}
		{
			string elementIdent;
			if( toker->curr()=='<' ){
				toker->next();elementIdent=parseIdent();
				while( toker->curr()=='.' && toker->lookAhead(1)==IDENT ){
					toker->next();elementIdent+="."+parseIdent();
				}
				elementIdent=qualifyName(elementIdent);parseChar('>');
			}
			if( t!="list" ) t=qualifyName(t);
		{
			a_ptr<ExprSeqNode> args(d_new ExprSeqNode());
		if( toker->curr()=='(' ){
			toker->next();
			if( toker->curr()!=')' ){
				delete args.release();args=parseExprSeq();
				if( toker->curr()!=')' ) exp("')'");
			}
			toker->next();
		}
		result=d_new NewNode( t,args.release(),elementIdent );
		}
		}
		break;
	case FIRST:
		toker->next();t=parseIdent();
		result=d_new FirstNode( t );
		break;
	case LAST:
		toker->next();t=parseIdent();
		result=d_new LastNode( t );
		break;
	case NULLCONST:
		result = d_new NullConstNode();
		toker->next();
		break;
	case INTCONST:
		result=d_new IntConstNode( atoi( toker->text() ) );
		toker->next();
		break;
	case FLOATCONST:
		result=d_new FloatConstNode( atof( toker->text() ) );
		toker->next();
		break;
	case STRINGCONST:
		t=toker->text();
		result=d_new StringConstNode( t.substr( 1,t.size()-2 ) );
		toker->next();
		break;
	case INTERPSTRING:
		t=toker->text();
		result=parseInterpolatedString(t);
		toker->next();
		break;
	case BINCONST:
		n=0;t=toker->text();
		for( k=1;k<t.size();++k ) n=(n<<1)|(t[k]=='1');
		result=d_new IntConstNode( n );
		toker->next();
		break;
	case HEXCONST:
		n=0;t=toker->text();
		for( k=1;k<t.size();++k ) n=(n<<4)|( isdigit(t[k]) ? t[k]&0xf : (t[k]&7)+9 );
		result=d_new IntConstNode( n );
		toker->next();
		break;
	case PI:
		result=d_new FloatConstNode( 3.1415926535897932384626433832795f );
		toker->next();break;
	case INFINITYCONST:
		result = d_new FloatConstNode(INFINITY);
		toker->next(); break;
	case BBTRUE:
		result=d_new IntConstNode( 1 );
		toker->next();break;
	case BBFALSE:
		result=d_new IntConstNode( 0 );
		toker->next();break;
	case IDENT:
		ident=parseIdent();
		tag=parseExprTypeTag(ident);
		if( toker->curr()=='.' && toker->lookAhead(2)=='(' ){
			toker->next();string member=parseIdent();
			toker->next();
			a_ptr<ExprSeqNode> args(parseExprSeq());
			if( toker->curr()!=')' ) exp("')'");
			toker->next();
			string prefix=namespaceNames.find(ident)!=namespaceNames.end() ? ident : qualifyName(ident);
			if( namespaceNames.find(prefix)!=namespaceNames.end() )
				result=d_new CallNode(qualifyName(ident+"."+member),"",args.release());
			else
				result=d_new MemberCallNode(d_new VarExprNode(d_new IdentVarNode(ident,tag,namespacePrefix)),member,args.release());
		}else if( toker->curr()=='.' &&
			(enumNames.find(ident)!=enumNames.end() || enumNames.find(qualifyName(ident))!=enumNames.end()) ){
			toker->next();string member=parseIdent();
			string enumIdent=enumNames.find(ident)!=enumNames.end() ? ident : qualifyName(ident);
			result=d_new VarExprNode(d_new IdentVarNode(enumIdent+"_"+member,"%"));
		}else if( toker->curr()=='.' && tolower(toker->textAhead(1))=="count" ){
			toker->next();string member=parseIdent();
			result=d_new MemberPropertyNode(d_new VarExprNode(d_new IdentVarNode(ident,tag,namespacePrefix)),member);
		}else if( toker->curr()=='(' && arrayDecls.find(qualifyName(ident))==arrayDecls.end() ){
			//must be a func
			toker->next();
			a_ptr<ExprSeqNode> exprs( parseExprSeq() );
			if( toker->curr()!=')' ) exp( "')'" );
			toker->next();
			result=d_new CallNode( qualifyName(ident),tag,exprs.release() );
		}else{
			//must be a var
			VarNode *var=parseVar( ident,tag );
			if( toker->curr()=='.' && toker->lookAhead(2)=='(' ){
				toker->next();string member=parseIdent();toker->next();
				a_ptr<ExprSeqNode> args(parseExprSeq());
				if( toker->curr()!=')' ) exp("')'");
				toker->next();
				result=d_new MemberCallNode(d_new VarExprNode(var),member,args.release());
			}else result=d_new VarExprNode( var );
		}
		break;
	default:
		if( !opt ) exp( "expression" );
	}
	return result;
}
