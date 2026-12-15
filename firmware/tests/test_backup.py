"""Prüft produktive Sicherungshandler mit simuliertem Flash und echtem SDK-cJSON."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from test_history_async import SDK as BASE_SDK

ROOT = Path(__file__).resolve().parents[1]
SDK = BASE_SDK
start = SDK.index('struct cJSON{};')
end = SDK.index('struct httpd_config_t', start)
SDK = SDK[:start] + '#include "cJSON.h"\n' + SDK[end:]
SDK = SDK.replace('using esp_err_t=int;', 'struct Panic{}; using esp_err_t=int;')
SDK = SDK.replace('#define ESP_ERROR_CHECK(n) assert((n)==ESP_OK)', '#define ESP_ERROR_CHECK(n) do{if((n)!=ESP_OK)throw Panic{};}while(false)')
SDK = SDK.replace('struct httpd_req_t {int content_len=0;const char*uri="";void*sess_ctx=nullptr;};', '''struct httpd_req_t {int content_len=0;const char*uri="";void*sess_ctx=nullptr;
std::string token="token",type="application/octet-stream";std::vector<uint8_t> body;size_t at=0;};''')
start = SDK.index('inline int nvs_open(')
end = SDK.index('inline int httpd_resp_set_status', start)
SDK = SDK[:start] + '''constexpr int NVS_READWRITE=1,NVS_READONLY=0,ESP_ERR_NVS_NOT_FOUND=-5;
extern std::map<std::string,std::vector<uint8_t>> values;
extern std::vector<std::string> namespaces;
extern std::string nvs_fail_key;
inline int nvs_open(const char*name,int mode,nvs_handle_t*out){
 if(mode==NVS_READONLY){bool found=false;for(auto &v:values)if(v.first.find(std::string(name)+"/")==0)found=true;if(!found)return ESP_ERR_NVS_NOT_FOUND;}
 namespaces.push_back(name);*out=namespaces.size()-1;return 0;}
inline int nvs_get_blob(nvs_handle_t h,const char*k,void*out,size_t*n){auto it=values.find(namespaces[h]+"/"+k);if(it==values.end())return ESP_ERR_NVS_NOT_FOUND;if(*n<it->second.size())return -1;*n=it->second.size();memcpy(out,it->second.data(),*n);return 0;}
inline int nvs_set_blob(nvs_handle_t h,const char*k,const void*p,size_t n){if(namespaces[h]+"/"+k==nvs_fail_key)return -1;values[namespaces[h]+"/"+k]={static_cast<const uint8_t*>(p),static_cast<const uint8_t*>(p)+n};return 0;}
inline int nvs_erase_key(nvs_handle_t h,const char*k){return values.erase(namespaces[h]+"/"+k)?0:ESP_ERR_NVS_NOT_FOUND;}
inline int nvs_commit(nvs_handle_t){return 0;}inline void nvs_close(nvs_handle_t){}
inline int nvs_flash_init(){return 0;}
''' + SDK[end:]
SDK = SDK.replace('return send_fail?-1:0;', 'return send_fail?-1:0;')
start = SDK.index('inline int httpd_resp_sendstr(')
end = SDK.index('inline int httpd_req_get_url_query_str', start)
SDK = SDK[:start] + '''extern std::vector<uint8_t> output;
inline int httpd_resp_sendstr(httpd_req_t*,const char*s){output.assign(s,s+strlen(s));return 0;}
inline int httpd_resp_send_chunk(httpd_req_t*,const char*p,size_t n){++sends;if(send_fail)return -1;if(n)output.insert(output.end(),p,p+n);return 0;}
inline int httpd_req_get_hdr_value_str(httpd_req_t*r,const char*k,char*out,size_t n){const auto&v=std::string(k)=="X-CSRF-Token"?r->token:r->type;if(v.empty())return -1;snprintf(out,n,"%s",v.c_str());return 0;}
inline int httpd_req_recv(httpd_req_t*r,char*out,size_t n){n=std::min(n,r->body.size()-r->at);if(!n)return -1;memcpy(out,r->body.data()+r->at,n);r->at+=n;return n;}
''' + SDK[end:]
SDK += r'''
struct esp_partition_t { std::string label; size_t address,size; };
constexpr int ESP_PARTITION_TYPE_DATA=1,ESP_PARTITION_SUBTYPE_ANY=255,ESP_PARTITION_SUBTYPE_DATA_UNDEFINED=6;
extern std::map<std::string,esp_partition_t> partitions;
extern std::map<std::string,std::vector<uint8_t>> flash;
extern int erase_fail,write_fail;
inline const esp_partition_t *esp_partition_find_first(int,int,const char*label){auto i=partitions.find(label);return i==partitions.end()?nullptr:&i->second;}
inline int esp_partition_register_external(void*,size_t at,size_t n,const char*label,int,int,const esp_partition_t**out){partitions[label]={label,at,n};flash[label].assign(n,255);*out=&partitions[label];return 0;}
inline int esp_flash_get_size(void*,uint32_t*out){*out=16*1024*1024;return 0;}
inline int esp_partition_read(const esp_partition_t*p,size_t at,void*out,size_t n){if(at+n>p->size)return -1;memcpy(out,flash[p->label].data()+at,n);return 0;}
inline int esp_partition_write(const esp_partition_t*p,size_t at,const void*in,size_t n){if(write_fail)return -1;if(at+n>p->size)return -1;auto*b=static_cast<const uint8_t*>(in);for(size_t i=0;i<n;++i){assert((flash[p->label][at+i]&b[i])==b[i]);flash[p->label][at+i]=b[i];}return 0;}
inline int esp_partition_erase_range(const esp_partition_t*p,size_t at,size_t n){if(erase_fail&&p->label=="pbx_schema")return -1;if(at+n>p->size)return -1;memset(flash[p->label].data()+at,255,n);return 0;}
struct esp_app_desc_t{const char*version="3.7.0";};
inline const esp_app_desc_t*esp_app_get_description(){static esp_app_desc_t d;return &d;}
using esp_timer_handle_t=int;
constexpr int ESP_TIMER_TASK=0;
struct esp_timer_create_args_t {void(*callback)(void*);void*arg;int dispatch_method;const char*name;bool skip;};
extern bool restart_scheduled;
inline int esp_timer_create(const esp_timer_create_args_t*,esp_timer_handle_t*out){*out=1;return 0;}
inline int esp_timer_start_once(esp_timer_handle_t,uint64_t){restart_scheduled=true;return 0;}
inline void esp_restart(){}
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
'''
TEST = r'''
#include "sdk.h"
#include "backup.cpp"
#include <iostream>
#include <fstream>
int held=0,allocations=0,sends=0,completed=0,closed=0,send_fail=0,allocation_fails=0,live_allocations=0;
int erase_fail=0,write_fail=0;
httpd_send_func_t send_override=nullptr;
std::vector<httpd_send_func_t> overrides;
size_t biggest_alloc=0;uint64_t clock_us=100000000;
std::map<std::string,esp_err_t(*)(httpd_req_t*)>handlers;
std::map<std::string,void(*)(void*)>tasks;std::string response_status;
std::vector<uint8_t> output;
std::map<std::string,std::vector<uint8_t>> values,flash;
std::vector<std::string> namespaces;
std::string nvs_fail_key;
std::map<std::string,esp_partition_t> partitions;
bool reserved=false,paused=false,pause_fail=false,restart_scheduled=false;
namespace http_connections {void touch(httpd_req_t*){} void protect_async(httpd_req_t*,bool){}}
bool operation_take(){if(reserved)return false;reserved=true;return true;}
void operation_give(){assert(reserved);reserved=false;}
bool ota_restart_allowed(){return true;}
bool bus_pause(){if(pause_fail)return false;paused=true;return true;}
void bus_resume(){paused=false;}
void*history_capture_allocate(size_t n){return heap_caps_malloc(n,0);}
void history_capture_release(void*p){heap_caps_free(p);}
void run(){try{tasks.at("backup")(nullptr);}catch(Stop&){}assert(live_allocations==0);}
template<class T> void put(const char*key,const T&v){auto*p=reinterpret_cast<const uint8_t*>(&v);values[key]={p,p+sizeof(v)};}
int main(int argc,char**argv){
 assert(argc==2);backup_register(nullptr,"token");
 pbx_backup::Settings original;original.present=15;original.wifi.version=2;
 strcpy(original.wifi.ssid,"Testnetz");strcpy(original.wifi.password,"Testpasswort");
 strcpy(original.mqtt.host,"broker.test");strcpy(original.mqtt.password,"Brokerpasswort");original.mqtt.enabled=1;
 original.options.display_ms=700;original.history.interval_s=42;assert(store_settings(original));
 const auto expected=values;
 // Ein Bild und eine Anordnung mit echter CRC in den produktiven Schema-Bänken.
 const auto *schema=schema_region();assert(schema);
 struct F {const esp_partition_t*p;bool read(size_t a,void*d,size_t n){return esp_partition_read(p,a,d,n)==0;}
 bool write(size_t a,const void*d,size_t n){return esp_partition_write(p,a,d,n)==0;}
 bool erase(size_t a,size_t n){return esp_partition_erase_range(p,a,n)==0;}} f{schema};
 std::ifstream in(argv[1],std::ios::binary);std::vector<uint8_t> png{std::istreambuf_iterator<char>(in),{}};
 schema_store::Record record;assert(schema_store::save(f,0,schema_store::image_bank,png.data(),png.size(),1,160,128,record));
 const std::string layout="{\"version\":1,\"items\":[{\"id\":\"S1\",\"x\":20,\"y\":40,\"visible\":true,\"label\":\"Speicher\"}]}";
 record={};assert(schema_store::save(f,2*schema_store::image_bank,schema_store::layout_bank,reinterpret_cast<const uint8_t*>(layout.data()),layout.size(),0,0,0,record));
 const auto expected_schema=flash["pbx_schema"];
 httpd_req_t req;req.uri="/api/backup/export";req.token="";assert(handler(&req)==ESP_FAIL);assert(!reserved&&response_status=="403 Forbidden");
 req.token="token";reserved=true;assert(handler(&req)==ESP_FAIL);assert(response_status=="409 Conflict");reserved=false;
 output.clear();assert(handler(&req)==ESP_OK);assert(reserved&&!paused);run();assert(!reserved&&!paused&&completed==1);
 auto backup=output;assert(backup.size()==pbx_backup::file_size&&valid(backup.data()));
 req.uri="/api/backup/restore";req.content_len=1;assert(handler(&req)==ESP_FAIL);assert(!reserved);
 req.content_len=backup.size();req.type="text/plain";assert(handler(&req)==ESP_FAIL);assert(response_status=="415 Unsupported Media Type");req.type="application/octet-stream";
 req.body=backup;req.body.back()^=1;assert(handler(&req)==0);run();assert(!reserved&&!paused&&values==expected);
 // Richtige äußere CRC darf ein beschädigtes Schemabild nicht durchlassen.
 req.body=backup;req.body[sizeof(Header)+sizeof(Settings)+schema_store::sector]=0;seal(req.body.data());
 assert(handler(&req)==0);run();assert(!reserved&&values==expected);
 req.body.assign(backup.begin(),backup.begin()+100);assert(handler(&req)==0);run();assert(!reserved&&!paused&&values==expected);
 allocation_fails=1;req.body=backup;assert(handler(&req)==0);run();assert(!reserved&&!paused);allocation_fails=0;
 pause_fail=true;assert(handler(&req)==0);run();assert(!reserved&&!paused);pause_fail=false;
 write_fail=1;assert(handler(&req)==0);run();assert(!reserved&&!paused&&!restart_scheduled&&values==expected);write_fail=0;
 // Erst beim Neustart übernehmen. Auch nach verlorener Antwort bleibt der Auftrag gültig.
 original.options.display_ms=900;put("pbx_options/options",original.options);
 assert(handler(&req)==0);run();assert(restart_scheduled&&reserved&&paused&&values!=expected);
 const auto staged=flash["pbx_restore"];
 backup_apply_pending();assert(values==expected&&flash["pbx_schema"]==expected_schema);
 assert(!header_valid(*reinterpret_cast<const Header*>(flash["pbx_restore"].data())));
 auto installed=flash["pbx_schema"];backup_apply_pending();assert(installed==flash["pbx_schema"]);
 // Abbruch bei der Schema-Übernahme: Marker bleibt erhalten, nächster Start wiederholt vollständig.
 flash["pbx_restore"]=staged;erase_fail=1;bool failed=false;
 try{backup_apply_pending();}catch(Panic&){failed=true;}assert(failed);
 assert(header_valid(*reinterpret_cast<const Header*>(flash["pbx_restore"].data())));
 erase_fail=0;backup_apply_pending();assert(values==expected&&flash["pbx_schema"]==expected_schema);
 // Fehler nach teilweise geschriebenen NVS-Einstellungen ebenfalls vollständig wiederholen.
 flash["pbx_restore"]=staged;nvs_fail_key="pbx_mqtt/settings";failed=false;
 try{backup_apply_pending();}catch(Panic&){failed=true;}assert(failed);
 assert(header_valid(*reinterpret_cast<const Header*>(flash["pbx_restore"].data())));
 nvs_fail_key.clear();backup_apply_pending();assert(values==expected);
 // Neustart simuliert: Vorgangssperre wird neu angelegt. Downloadabbruch räumt alles frei.
 reserved=paused=restart_scheduled=false;req.uri="/api/backup/export";req.content_len=0;req.body.clear();send_fail=1;
 assert(handler(&req)==0);run();assert(!reserved&&!paused&&closed>0);
 std::cout<<"Bestanden: echte Sicherungshandler, Einstellungen und Schema, Token und Vorgangsschutz, beschädigte und verkürzte Dateien, Speicher- und Schreibfehler, Neustart und wiederholbare Übernahme nach Abbruch.\n";
}
'''

class BackupTest(unittest.TestCase):
    def test_actual_backup_handlers(self):
        sdk = os.environ.get("PROBUSX_IDF_PATH")
        if not sdk:
            self.skipTest("PROBUSX_IDF_PATH für die SDK-Prüfung setzen")
        cjson = Path(sdk) / "components/json/cJSON"
        with tempfile.TemporaryDirectory() as folder:
            d = Path(folder)
            (d / "sdk.h").write_text(SDK)
            (d / "test.cpp").write_text(TEST)
            (d / "cJSON.h").symlink_to(cjson / "cJSON.h")
            for name in ['esp_http_server.h', 'esp_heap_caps.h', 'esp_timer.h', 'esp_app_desc.h',
                         'esp_partition.h', 'esp_flash.h', 'esp_system.h', 'esp_log.h', 'nvs.h',
                         'nvs_flash.h', 'freertos/FreeRTOS.h', 'freertos/semphr.h',
                         'freertos/task.h', 'freertos/queue.h', 'lwip/sockets.h']:
                file = d / name
                file.parent.mkdir(exist_ok=True)
                file.write_text('#include "sdk.h"\n')
            subprocess.run(['gcc', '-c', str(cjson / 'cJSON.c'), '-o', str(d / 'cjson.o')], check=True)
            subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', str(d),
                            '-I', str(ROOT / 'src'), str(d / 'test.cpp'), str(d / 'cjson.o'),
                            '-o', str(d / 'test')], check=True)
            subprocess.run([str(d / 'test'), str(ROOT.parent / 'tests/display.png')], check=True)

if __name__ == '__main__':
    unittest.main()
