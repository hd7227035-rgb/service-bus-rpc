#pragma once
#include "source/database/service_store.hpp"
#include <muduo/net/http/HttpRequest.h>
#include <muduo/net/http/HttpResponse.h>
#include <jsoncpp/json/json.h>
#include <functional>
#include <map>
#include <memory>
#include <set>

namespace myrpc::dashboard {
inline void respond(const muduo::net::HttpRequest& req, muduo::net::HttpResponse* resp,
                    const std::shared_ptr<database::ServiceStore>& store,
                    const std::function<std::map<std::string, std::set<Address>>()>& liveSnapshot) {
    resp->addHeader("Cache-Control", "no-store");
    resp->addHeader("X-Content-Type-Options", "nosniff");
    if (req.method() != muduo::net::HttpRequest::kGet) {
        resp->setStatusCode(static_cast<muduo::net::HttpResponse::HttpStatusCode>(405));
        resp->setStatusMessage("Method Not Allowed");
        resp->addHeader("Allow", "GET");
        resp->setBody("Method Not Allowed\n");
        return;
    }
    if (req.path() == "/api/services") {
        try {
            Json::Value root(Json::objectValue), rows(Json::arrayValue);
            // 空存储代表注册中心的纯内存模式；不把历史记录冒充为实时指标。
            if (store) for (const auto& record : store->snapshot()) {
                Json::Value row(Json::objectValue);
                row["method"] = record.method;
                row["host"] = record.host.first;
                row["port"] = record.host.second;
                row["status"] = record.online ? "online" : "offline";
                rows.append(row);
            }
            root["services"] = rows;
            root["source"] = store ? "service_store" : "not_configured";
            Json::StreamWriterBuilder writer;
            writer["indentation"] = "";
            resp->setStatusCode(muduo::net::HttpResponse::k200Ok);
            resp->setStatusMessage("OK");
            resp->setContentType("application/json; charset=utf-8");
            resp->setBody(Json::writeString(writer, root));
        } catch (const std::exception&) {
            resp->setStatusCode(static_cast<muduo::net::HttpResponse::HttpStatusCode>(503));
            resp->setStatusMessage("Service Unavailable");
            resp->setContentType("application/json; charset=utf-8");
            resp->setBody("{\"error\":\"storage_unavailable\"}");
        }
        return;
    }
    if (req.path() == "/api/discovery") {
        Json::Value root(Json::objectValue), rows(Json::arrayValue);
        for (const auto& [method, hosts] : liveSnapshot()) {
            for (const auto& [ip, port] : hosts) {
                Json::Value row(Json::objectValue);
                row["method"] = method;
                row["host"] = ip;
                row["port"] = port;
                rows.append(row);
            }
        }
        root["providers"] = rows;
        Json::StreamWriterBuilder writer;
        writer["indentation"] = "";
        resp->setStatusCode(muduo::net::HttpResponse::k200Ok);
        resp->setStatusMessage("OK");
        resp->setContentType("application/json; charset=utf-8");
        resp->setBody(Json::writeString(writer, root));
        return;
    }

    if (req.path() != "/") {
        resp->setStatusCode(muduo::net::HttpResponse::k404NotFound);
        resp->setStatusMessage("Not Found");
        resp->setBody("Not Found\n");
        return;
    }
    resp->setStatusCode(muduo::net::HttpResponse::k200Ok);
    resp->setStatusMessage("OK");
    resp->setContentType("text/html; charset=utf-8");
    resp->setBody(R"HTML(<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>服务注册状态</title><style>
body{font:16px system-ui,sans-serif;max-width:980px;margin:3rem auto;padding:0 1rem;color:#253044;background:#f7f9fc}
h1{font-size:1.6rem}button{padding:.5rem 1rem;cursor:pointer}table{width:100%;border-collapse:collapse;background:white;margin-top:1rem}
th,td{text-align:left;border-bottom:1px solid #e2e6ec;padding:.8rem}th{background:#edf2f8}
.online{color:#097748}.offline{color:#8a4141}#message{margin:1rem 0;color:#555}
</style></head><body><h1>服务注册状态</h1>
<p>展示已持久化的服务记录；在线状态由注册连接写入数据库。此处不展示 RPC 调用量或调用日志。</p>
<h2>当前可发现的服务（活连接）</h2><p id="liveStatus" role="status"></p>
<table><thead><tr><th>方法</th><th>主机</th><th>端口</th></tr></thead><tbody id="liveRows"></tbody></table>
<h2>数据库中的历史注册记录</h2>
<p>下面是持久化记录；数据库状态可能因写入失败而滞后，服务发现以活连接为准。</p>
<button id="refresh">刷新</button><span id="message" role="status"></span>
<table><thead><tr><th>服务方法</th><th>主机</th><th>端口</th><th>状态</th></tr></thead><tbody id="rows"></tbody></table>
<script>
async function refresh(){
 const message=document.getElementById('message'), tbody=document.getElementById('rows');
 const liveStatus=document.getElementById('liveStatus'), liveRows=document.getElementById('liveRows');
 try{
  const response=await fetch('/api/discovery',{cache:'no-store'});
  if(!response.ok) throw new Error('HTTP '+response.status);
  const providers=(await response.json()).providers;liveRows.replaceChildren();
  for(const item of providers){
   const tr=document.createElement('tr');
   for(const value of [item.method,item.host,item.port]){
    const td=document.createElement('td');td.textContent=value;tr.appendChild(td);
   }liveRows.appendChild(tr);
  }
  liveStatus.textContent='当前可发现 '+providers.length+' 个方法/节点组合';
 }catch(e){liveStatus.textContent='实时服务读取失败：'+e.message;}
 try{
  const response=await fetch('/api/services',{cache:'no-store'});
  if(!response.ok) throw new Error('HTTP '+response.status);
  const data=await response.json();tbody.replaceChildren();
  for(const item of data.services){
   const tr=document.createElement('tr');
   for(const value of [item.method,item.host,item.port,item.status]){
    const td=document.createElement('td');td.textContent=value;
    if(value===item.status) td.className=item.status==='online'?'online':'offline';
    tr.appendChild(td);
   }tbody.appendChild(tr);
  }
  message.textContent=data.source==='not_configured'?'未配置持久化存储（当前不展示服务）':
   '共 '+data.services.length+' 条记录 · '+new Date().toLocaleTimeString();
 }catch(e){message.textContent='读取失败：'+e.message;}
}
document.getElementById('refresh').addEventListener('click',refresh);refresh();
setInterval(refresh,3000);
</script></body></html>)HTML");
}
} // namespace myrpc::dashboard
