import assert from "node:assert/strict";
import {spawn} from "node:child_process";
import {createServer} from "node:http";
import {once} from "node:events";
import {mkdtemp, mkdir, writeFile, readFile, stat, readdir, rm, open} from "node:fs/promises";
import {tmpdir} from "node:os";
import {join, resolve} from "node:path";

const binary = resolve(process.argv[2] ?? "build/gcc/zai-cli-local-test");
const root = await mkdtemp(join(tmpdir(), "zai-cli-test-"));
const state = join(root, "zai-cli");
const env = {...process.env, USER_AGENT: process.env.USER_AGENT || navigator.userAgent, ZAI_API_KEY:"", XDG_STATE_HOME: root, PATH: root + ":" + process.env.PATH,
    NO_PROXY:"127.0.0.1", no_proxy: "127.0.0.1"};
type Chat = {model:string, messages:{role:string,content:string}[], stream:boolean,
    max_tokens:number, reasoning_effort?:string, thinking?:{type:string},
    response_format?:{type:string}, temperature?:number, top_p?:number, do_sample?:boolean};
const requests:Chat[] = [];
let catalogBody: unknown = {data: [{id:"glm-5.4"}, {id:"glm-4.5"}, {id:"glm-4.5-air"}, {id:"glm-5.4"}]};
let catalogStatus = 200;
let catalogRequests = 0;
let held: (()=>void) | undefined;
const server = createServer(async (req,res) => {
    if (req.url === "/api/paas/v4/models") {
        ++catalogRequests;
        assert.equal(req.method, "GET");
        assert.equal(req.headers["user-agent"], env.USER_AGENT);
        if (req.headers.authorization !== "Bearer mock-standard-key") {
            res.writeHead(401);
            res.end("PRIVATE: " + req.headers.authorization);
            return;
        }
        res.writeHead(catalogStatus, {Location:"/must-never-follow"});
        res.end(JSON.stringify(catalogBody));
        return;
    }
    assert.equal(req.method, "POST");
    assert.equal(req.url,"/api/paas/v4/chat/completions");
    assert.equal(req.headers.authorization, "Bearer mock-standard-key");
    assert.equal(req.headers["user-agent"], env.USER_AGENT);
    let raw = "";
    for await (const piece of req) raw += piece;
    const body:Chat = JSON.parse(raw);
    requests.push(body);
    const question=body.messages.at(-1)?.content;
    if (question==="deny" || (question==="partial group" && body.model==="glm-5.4")) {
        res.writeHead(401,{"Content-Type":"application/json"});
        res.end(JSON.stringify({error:{code:"1001",message:"unauthorized"}}));
        return;
    }
    res.writeHead(200,{"Content-Type":"text/event-stream"});
    const event = (data:unknown) => res.write("data: "+JSON.stringify(data)+"\r\n\r\n");
    event({model:question==="wrong model" ? "different" : body.model,choices:[{delta:{reasoning_content:"private reasoning"}}]});
    event({choices:[{delta:{content:question==="Return a JSON object." ? '{"ok":true}' : "Visible text."}}]});
    if (question==="hold") { held?.(); return; }
    if (question==="truncated") {res.end(); return;}
    event({model:body.model,choices:[{delta:{},finish_reason:"stop"}],
        usage:{prompt_tokens:20,prompt_tokens_details:{cached_tokens:5},completion_tokens:10}});
    res.end("data: [DONE]\r\n\r\n");
});
server.listen(0,"127.0.0.1");
await once(server,"listening");
const address=server.address();
assert.ok(address && typeof address!=="string");
const testEnv={...env,ZAI_TEST_PORT:String(address.port)};
function start(args:string[],input="") {
    const child=spawn(binary,args,{cwd:root,env:testEnv,stdio:"pipe"});
    let out="",err="";
    child.stdout.setEncoding("utf8").on("data",s=>out+=s);
    child.stderr.setEncoding("utf8").on("data",s=>err+=s);
    child.stdin.on("error",()=>{});
    child.stdin.end(input);
    const result=once(child,"close").then(([code])=>({code,out,err}));
    return {child,result};
}
async function check(args:string[],code=0,input="") {
    const result=await start(args,input).result;
    assert.equal(result.code,code,JSON.stringify({args,...result}));
    return result;
}
try {
    await writeFile(join(root,"systemd-creds"),"#!/bin/sh\nexec cat\n",{mode:0o700});
    await writeFile(join(root,"one.txt"),"first\nsecond\n");
    await writeFile(join(root,"two.txt"),"third\n");
    const sgr = /\x1b\[[0-9;]+m/g;
    for (const args of [["--help"], ["models","--help"], ["group","add","--help"], []]) {
        const colorEnv = testEnv as NodeJS.ProcessEnv;
        colorEnv.NO_COLOR="";
        colorEnv.CLICOLOR_FORCE="0";
        const plain=(await check(args)).out;
        assert.ok(!plain.includes("\x1b"));
        colorEnv.CLICOLOR_FORCE="1";
        const colored=(await check(args)).out;
        assert.ok(colored.includes("\x1b[1;32mOPTIONS:"));
        assert.ok(colored.includes("\x1b[1;36m-h,"));
        assert.equal(colored.replace(sgr,""),plain);
        colorEnv.NO_COLOR="1";
        assert.equal((await check(args)).out,plain);
        colorEnv.CLICOLOR_FORCE="0";
    }
    await check(["status"],7);
    await check(["auth","set"],0,"mock-standard-key\n");
    await check(["auth","set"],3,"other");
    await check(["status"]);
    await check(["models","save","flash","glm-5.3-flash"]);
    assert.match((await check(["show","flash"])).out,/0.15/);
    assert.match((await check(["find","5.3 flash"])).out,/glm-5.3-flashx/);
    await check(["-m","glm-5.3","--privacy","zdr","hello"],2);
    await check(["-m","glm-5.3","-e","xhigh","hello"],2);
    await check(["--session","missing","hello"],2);
    await check(["-m","glm-5.3","-f","*.absent","hello"],2);
    assert.equal(requests.length,0);
    const first=await check(["-m","flash","--session","chat","-s","instructions","-e","high","-f","*.txt","-f","one.txt","--","-"],0,"first question");
    assert.equal(first.out,"Visible text.");
    const body=requests[0];
    assert.equal(body.model,"glm-5.3-flash");
    assert.deepEqual(Object.keys(body).sort(),["model","messages","thinking","stream","max_tokens","reasoning_effort"].sort());
    assert.deepEqual(body.thinking,{type:"enabled"});
    assert.equal(body.reasoning_effort,"high");
    assert.equal(body.max_tokens,64000);
    assert.equal(body.messages[0].content,"instructions");
    assert.match(body.messages[1].content,/2 \| second/);
    assert.match(body.messages[1].content,/1 \| third/);
    assert.match(body.messages[1].content,/first question/);
    assert.match(first.err,/estimated cost \$0\.000007/);
    await check(["--session","chat","second"]);
    assert.equal(requests[1].messages[2].content,"Visible text.");
    const history=await readFile(join(state,"sessions/chat.json"),"utf8");
    assert.equal(JSON.parse(history).history.length,4);
    assert.ok(!history.includes("private reasoning"));
    const limited=await check(["--session","chat","truncated"],6);
    assert.equal(limited.out,"Visible text.");
    const denied=await check(["--session","chat","deny"],5);
    assert.match(denied.err,/1001/);
    assert.equal(await readFile(join(state,"sessions/chat.json"),"utf8"),history);
    assert.equal(requests.length,4);
    await check(["group","add","pair","flash,glm-4.7"]);
    await check(["-g","pair","-e","high","hello"],2);
    assert.equal(requests.length,4);
    const grouped=await check(["-g","pair","--session","team","question"]);
    assert.match(grouped.out,/===== glm-4\.7 =====\nVisible text/);
    assert.match(grouped.out,/===== glm-5\.3-flash =====\nVisible text/);
    await check(["-g","pair","--session","team","next"]);
    assert.equal(requests.length,8);
    for(const item of requests.slice(6)) assert.equal(item.messages.length,3);
    const started=new Promise<void>(resolve=>held=resolve);
    const active=start(["--session","chat","hold"]);
    await started;
    await check(["--session","chat","busy"],3);
    active.child.kill("SIGINT");
    assert.equal((await active.result).code,8);
    assert.equal(requests.length,9);
    assert.equal(await readFile(join(state,"sessions/chat.json"),"utf8"),history);
    assert.match((await check(["spend","--since","today"])).out,/Calls: 9 \(unknown cost: 3\)/);
    for (const name of await readdir(join(state,"answers"))) {
        assert.equal((await stat(join(state,"answers",name))).mode & 0o777,0o600);
    }
    const ledger=await readFile(join(state,"costs.jsonl"),"utf8");
    assert.ok(!ledger.includes("mock-standard-key"));
    const costFile=join(state,"costs.jsonl");
    await writeFile(costFile,ledger+'{"incomplete":');
    const partial=await check(["spend"],7);
    assert.equal(partial.out,(await check(["spend","--since","all"],7)).out);
    assert.match(partial.out,/Calls: 9/);
    assert.match(partial.err,/totals are partial/);
    await writeFile(costFile,ledger);
    await check(["logout"]);
    await check(["status"],7);
    testEnv.ZAI_API_KEY="mock-standard-key";
    assert.match((await check(["status"])).out,/ZAI_API_KEY/);
    assert.match((await check(["show","glm-5.4"])).out,/offline profiles/);
    const cold = await check(["-m","glm-5.4","cold"]);
    assert.equal(cold.out, "Visible text.");
    assert.equal(catalogRequests,0);
    assert.equal(requests.at(-1)!.model,"glm-5.4");

    const catalogFile = join(state,"catalog.json");
    await writeFile(catalogFile, JSON.stringify({ids:["glm-5.3"],checked:"2026-11-28T01:02:03Z"}), {mode:0o600});
    assert.match((await check(["show","glm-5.4"])).out,/legacy public schema/);
    await check(["-m","glm-5.4","legacy"]);
    assert.equal(requests.at(-1)!.model,"glm-5.4");
    assert.equal(catalogRequests,0);
    await check(["find","--refresh","5.4"]);
    assert.equal(catalogRequests,1);
    assert.match((await check(["show","glm-5.4"])).out,/Listed in last authenticated catalog: yes/);
    const allModels = await check(["find"]);
    assert.equal((await check(["show"])).out, allModels.out);
    assert.equal((await check(["models","show"])).out, allModels.out);
    assert.match(allModels.out,/^glm-4\.5-air$/m);
    assert.match(allModels.out,/^glm-5\.4$/m);
    assert.equal(catalogRequests,1);
    const cached = await readFile(catalogFile,"utf8");
    assert.deepEqual(JSON.parse(cached).ids,["glm-4.5","glm-4.5-air","glm-5.4"]);
    assert.equal(JSON.parse(cached).source,"models_api");
    assert.equal((await stat(catalogFile)).mode & 0o777,0o600);
    assert.ok(!cached.includes(testEnv.ZAI_API_KEY));

    testEnv.ZAI_API_KEY="invalid-dummy-token";
    const forbidden = await check(["find","--refresh"],5);
    assert.match(forbidden.err,/HTTP 401/);
    assert.ok(!forbidden.err.includes(testEnv.ZAI_API_KEY));
    testEnv.ZAI_API_KEY="";
    const getsBeforeMissingKey=catalogRequests;
    await check(["find","--refresh"],7);
    assert.equal(catalogRequests,getsBeforeMissingKey);
    testEnv.ZAI_API_KEY="mock-standard-key";
    for (const malformed of [{}, {data:"invalid"}, {data:[{id:"good"},{id:".."}]}]) {
        catalogBody=malformed;
        await check(["find","--refresh"],5);
        assert.equal(await readFile(catalogFile,"utf8"),cached);
    }
    catalogStatus=302;
    assert.match((await check(["find","--refresh"],5)).err,/HTTP 302/);
    assert.equal(await readFile(catalogFile,"utf8"),cached);
    catalogStatus=200;

    await check(["save","old","glm-4.5"]);
    await check(["group","add","old-pair","glm-5.4,glm-4.5"]);
    await check(["-m","glm-4.5","--session","pinned","setup"]);
    catalogBody={data:[{id:"glm-5.4"},{id:"glm-4.5-air"}]};
    await check(["find","--refresh"]);
    const postsBeforeStale=requests.length;
    assert.match((await check(["list"])).out,/old glm-4.5/);
    assert.match((await check(["show","old"],4)).err,/old.*glm-4.5/);
    await check(["-m","old","reject"],4);
    await check(["--session","pinned","reject"],4);
    await check(["-g","old-pair","reject"],4);
    await check(["group","remove","old-pair","glm-4.5"]);
    await check(["remove","old"]);
    const unsupported=await check(["-m","glm-5.4","-e","medium","reject"],2);
    assert.match(unsupported.err,/low, high and max/);
    assert.equal(requests.length,postsBeforeStale);

    catalogBody={data:[]};
    const empty=await check(["find","--refresh"]);
    assert.match(empty.err,/0 model IDs/);
    assert.equal(JSON.parse(await readFile(catalogFile,"utf8")).ids.length,0);
    assert.match((await check(["show","glm-5.4"])).out,/Listed in last authenticated catalog: no/);
    await check(["show","glm-4.5-air"],4);
    catalogBody={data:[{id:"glm-5.4"}]};
    await check(["find","--refresh"]);
    await check(["-m","glm-5.4","--session","new54","first"]);
    assert.deepEqual(Object.keys(requests.at(-1)!).sort(),["messages","model","stream"]);
    await check(["--session","new54","second"]);
    assert.deepEqual(requests.at(-1)!.messages[1],{role:"assistant",content:"Visible text.",reasoning_content:"private reasoning"});
    const wrong=await check(["--session","new54","wrong model"],5);
    assert.equal(wrong.out,"");
    assert.equal(JSON.parse(await readFile(join(state,"sessions/new54.json"),"utf8")).history.length,4);
    assert.match((await check(["spend"])).out,/Calls: 15 \(unknown cost: 5\)/);
    await writeFile(catalogFile,"corrupt");
    await check(["list"]);
    await check(["models","remove","flash"]);
    await check(["group","list"]);
    await check(["group","remove","old-pair"]);

    // Standard chat options.
    await check(["find","--refresh"]);
    assert.match((await check(["show","glm-5.4"])).out,/Default output budget: provider default/);
    const priced=await check(["-m","glm-5.4","-e","high","--max-output-tokens","128","hello"]);
    assert.equal(requests.at(-1)?.reasoning_effort,"high");
    assert.deepEqual(requests.at(-1)?.thinking,{type:"enabled"});
    assert.equal(requests.at(-1)?.max_tokens,128);
    assert.match(priced.err,/estimated cost \$0\.000066/);
    const structured=await check(["-m","glm-5.4","--session","json-test","--json",
        "--temperature","0","--top-p","0.01","Return a JSON object."]);
    assert.equal(structured.out,'{"ok":true}');
    assert.deepEqual(requests.at(-1)?.response_format,{type:"json_object"});
    assert.equal(requests.at(-1)?.temperature,0);
    assert.equal(requests.at(-1)?.top_p,0.01);
    const jsonSession=join(state,"sessions/json-test.json");
    const validJsonHistory=await readFile(jsonSession,"utf8");
    const invalid=await check(["--json","--session","json-test","invalid JSON"],5);
    assert.equal(invalid.out,"");
    assert.match(invalid.err,/valid JSON object/);
    assert.equal(await readFile(jsonSession,"utf8"),validJsonHistory);
    const records=(await readFile(join(state,"costs.jsonl"),"utf8")).trim().split("\n")
        .map(line=>JSON.parse(line));
    const [pending,result]=records.slice(-2);
    assert.equal(await readFile(pending.answer,"utf8"),"Visible text.");
    assert.equal((await stat(pending.answer)).mode & 0o777,0o600);
    assert.equal(result.call_id,pending.call_id);
    assert.equal(result.status,5);
    assert.equal(result.prompt_tokens,20);
    assert.equal(result.cached_tokens,5);
    assert.equal(result.completion_tokens,10);
    assert.ok(Math.abs(result.estimated_usd-0.0000663)<1e-12);
    assert.equal((await check(["-m","glm-5.3-flash","--json","Return a JSON object."])).out,'{"ok":true}');
    const full=await open("/dev/full","w");
    try {
        const child=spawn(binary,["-m","glm-5.4","--json","Return a JSON object."],
            {cwd:root,env:testEnv,stdio:["ignore",full.fd,"pipe"]});
        let err="";
        child.stderr.setEncoding("utf8").on("data",s=>err+=s);
        const [code]=await once(child,"close");
        assert.equal(code,9,err);
        assert.match(err,/could not write answer to standard output/);
        assert.match(err,/answer file:/);
    } finally {
        await full.close();
    }
    await check(["-m","glm-5.4","--no-sample","hello"]);
    assert.equal(requests.at(-1)?.do_sample,false);
    const beforeInvalid=requests.length;
    for (const [option,value] of [["--temperature","NaN"],["--temperature","1.01"],["--top-p","0"]]) {
        const rejected=await check(["-m","glm-5.4",option,value,"hello"],2);
        assert.match(rejected.err,new RegExp(option));
    }
    for (const option of ["--temperature","--top-p"])
        await check(["-m","glm-5.4","--no-sample",option,"0.5","hello"],2);
    await check(["-m","glm-4.7","--json","hello"],2);
    await check(["-g","pair","--json","hello"],2);
    for (const option of [["--json"],["--no-sample"],["--temperature","0"],["--top-p","0.5"]])
        assert.match((await check([...option,"show","glm-5.4"],2)).err,/question options/);
    assert.equal(requests.length,beforeInvalid);

    const legal="glm-5.3-flashx-legal";
    const futureFlash="glm-5.4-flash";
    await check(["show",legal],4);
    await writeFile(catalogFile,JSON.stringify({
        source:"models_api",checked:"2026-11-28T01:02:03Z",ids:[legal,futureFlash],
    }),{mode:0o600});
    await check(["show",legal],4);
    assert.match((await check(["show",futureFlash])).out,/Listed in last authenticated catalog: yes/);
    const preferred=["glm-5.4","glm-5.3","glm-5.3-flash","glm-5.3-flashx",futureFlash];
    catalogBody={data:[legal,...preferred].map(id=>({id}))};
    const refreshed=await check(["find","--refresh"]);
    const listed=refreshed.out.trim().split("\n");
    assert.ok(!listed.includes(legal));
    for (const id of preferred)
        assert.ok(listed.includes(id),id);
    await check(["-m",legal,"reject"],4);
    assert.equal(requests.length,beforeInvalid);
    await check(["-m",futureFlash,"hello"]);
    assert.equal(requests.at(-1)?.model,futureFlash);

    await check(["group","add","recovery","glm-5.4,glm-5.3-flash"]);
    const groupArgs=["-g","recovery","--session","recovery"];
    const markerPath=join(state,"group-sessions","recovery.json");
    const groupMarker=async()=>JSON.parse(await readFile(markerPath,"utf8"));
    const prompts=(request:Chat)=>request.messages.filter(message=>message.role==="user")
        .map(message=>message.content);
    await check([...groupArgs,"partial group"],5);
    await check([...groupArgs,"first completed"]);
    assert.deepEqual(requests.slice(-2).map(prompts),[["first completed"],["first completed"]]);
    assert.equal((await groupMarker()).rounds,1);
    await check([...groupArgs,"partial group"],5);
    assert.equal((await groupMarker()).rounds,1);
    await check([...groupArgs,"second completed"]);
    const completed=["first completed","second completed"];
    assert.deepEqual(requests.slice(-2).map(prompts),[completed,completed]);
    assert.equal((await groupMarker()).rounds,2);

    const legacyMarker=await groupMarker();
    delete legacyMarker.rounds;
    await writeFile(markerPath,JSON.stringify(legacyMarker));
    const legacyMember=join(state,"group-histories","recovery","recovery","sessions","glm-5.3-flash.json");
    const legacyHistory=JSON.parse(await readFile(legacyMember,"utf8"));
    legacyHistory.history.push({role:"user",content:"legacy partial"},{role:"assistant",content:"legacy answer"});
    await writeFile(legacyMember,JSON.stringify(legacyHistory));
    await check([...groupArgs,"recovered legacy"]);
    const recovered=[...completed,"recovered legacy"];
    assert.deepEqual(requests.slice(-2).map(prompts),[recovered,recovered]);
    assert.equal((await groupMarker()).rounds,3);
    const beforeRefusal=requests.length;
    await check(["group","remove","recovery","glm-5.4"]);
    const changed=await check([...groupArgs,"reject changed membership"],3);
    assert.match(changed.err,/membership changed/);
    await check(["group","add","recovery","glm-5.4"]);
    await rm(legacyMember);
    const missing=await check([...groupArgs,"reject missing history"],3);
    assert.match(missing.err,/missing committed history/);
    assert.equal(requests.length,beforeRefusal);
    console.log("CLI checks passed: authentication, catalog, aliases, attachments, wire format, sessions, failures, groups, interruption, ledger and private files.");
} finally {
    server.closeAllConnections();
    server.close();
    await rm(root,{recursive:true,force:true});
}
