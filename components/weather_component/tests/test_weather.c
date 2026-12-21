#include "hs_weather_model.h"
#include "cJSON.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int checks;
#define CHECK(x) do { ++checks; if (!(x)) { fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); exit(1); } } while (0)

static char *fixture;
static cJSON *document(void) { cJSON *r=cJSON_Parse(fixture); CHECK(r); return r; }
static cJSON *field(cJSON *o,const char *k) { return cJSON_GetObjectItemCaseSensitive(o,k); }
static void verify(cJSON *r, bool expected)
{
    char *body = cJSON_PrintUnformatted(r);
    hs_weather_forecast_t out,before;
    memset(&out,0xa5,sizeof(out)); before=out;
    CHECK(body);
    CHECK(hs_weather_parse(body,strlen(body),&out)==expected);
    if (!expected) CHECK(memcmp(&out,&before,sizeof(out))==0);
    free(body); cJSON_Delete(r);
}

int main(int argc,char **argv)
{
    CHECK(argc==2);
    FILE *f=fopen(argv[1],"rb"); CHECK(f);
    CHECK(fseek(f,0,SEEK_END)==0);
    long n=ftell(f); CHECK(n>0 && n<HS_WEATHER_JSON_LIMIT);
    rewind(f); fixture=calloc((size_t)n+1,1); CHECK(fixture);
    CHECK(fread(fixture,1,(size_t)n,f)==(size_t)n); fclose(f);
    hs_weather_forecast_t parsed;
    CHECK(hs_weather_parse(fixture,(size_t)n,&parsed));
    CHECK(parsed.days[0].minimum_c<=parsed.days[0].maximum_c);
    CHECK(strlen(parsed.days[0].date)==10);
    CHECK(!hs_weather_parse(NULL,10,&parsed));
    CHECK(!hs_weather_parse(fixture,0,&parsed));
    CHECK(!hs_weather_parse(fixture,(size_t)n,NULL));
    CHECK(!hs_weather_parse(fixture,HS_WEATHER_JSON_LIMIT+1,&parsed));
    CHECK(!hs_weather_parse(fixture,(size_t)n-5,&parsed));
    CHECK(!hs_weather_parse("{} trailing",11,&parsed));
    CHECK(!hs_weather_parse("{}\0junk",7,&parsed));
    CHECK(!hs_weather_parse("{}",2,&parsed));
    char deep[80]; memset(deep,'[',30); memset(deep+30,']',30);
    CHECK(!hs_weather_parse(deep,60,&parsed));

    cJSON *r=document(); cJSON_DeleteItemFromObjectCaseSensitive(r,"current"); verify(r,false);
    r=document(); cJSON_ReplaceItemInObjectCaseSensitive(field(r,"current"),"temperature_2m",cJSON_CreateString("25")); verify(r,false);
    r=document(); cJSON_ReplaceItemInObjectCaseSensitive(field(r,"current"),"temperature_2m",cJSON_CreateNull()); verify(r,false);
    r=document(); cJSON_ReplaceItemInObjectCaseSensitive(field(r,"current"),"temperature_2m",cJSON_CreateNumber(101)); verify(r,false);
    r=document(); cJSON_ReplaceItemInObjectCaseSensitive(field(r,"current"),"weather_code",cJSON_CreateNumber(2.5)); verify(r,false);
    r=document(); cJSON_ReplaceItemInObjectCaseSensitive(field(r,"current"),"weather_code",cJSON_CreateNumber(100)); verify(r,false);
    r=document(); cJSON_ReplaceItemInObjectCaseSensitive(field(r,"current"),"relative_humidity_2m",cJSON_CreateNumber(101)); verify(r,false);
    r=document(); cJSON_ReplaceItemInObjectCaseSensitive(field(r,"current"),"wind_speed_10m",cJSON_CreateNumber(-1)); verify(r,false);
    r=document(); cJSON_ReplaceItemInObjectCaseSensitive(field(r,"current_units"),"temperature_2m",cJSON_CreateString("F")); verify(r,false);
    r=document(); cJSON_ReplaceItemInObjectCaseSensitive(field(r,"daily_units"),"precipitation_probability_max",cJSON_CreateString("fraction")); verify(r,false);
    r=document(); cJSON_DeleteItemFromArray(field(field(r,"daily"),"time"),2); verify(r,false);
    r=document(); cJSON_ReplaceItemInArray(field(field(r,"daily"),"temperature_2m_min"),0,cJSON_CreateNumber(99)); verify(r,false);
    r=document(); cJSON_ReplaceItemInArray(field(field(r,"daily"),"temperature_2m_max"),0,cJSON_CreateNull()); verify(r,false);
    r=document(); cJSON_ReplaceItemInArray(field(field(r,"daily"),"precipitation_probability_max"),1,cJSON_CreateNumber(-1)); verify(r,false);
    r=document(); cJSON_ReplaceItemInObjectCaseSensitive(field(r,"current"),"time",cJSON_CreateString("2026-13-01T12:00")); verify(r,false);
    r=document(); cJSON_ReplaceItemInObjectCaseSensitive(field(r,"current"),"time",cJSON_CreateString("2026-10-13T25:00")); verify(r,false);
    r=document(); cJSON_ReplaceItemInArray(field(field(r,"daily"),"time"),0,cJSON_CreateString("2026-02-30")); verify(r,false);
    r=document(); cJSON_ReplaceItemInArray(field(field(r,"daily"),"time"),1,cJSON_CreateString("2026-12-31")); verify(r,false);
    r=document(); cJSON_ReplaceItemInObjectCaseSensitive(field(r,"current"),"relative_humidity_2m",cJSON_CreateNull()); verify(r,true);
    r=document(); cJSON_ReplaceItemInArray(field(field(r,"daily"),"precipitation_probability_max"),1,cJSON_CreateNull()); verify(r,true);
    r=document(); cJSON *dates=field(field(r,"daily"),"time");
    cJSON_ReplaceItemInObjectCaseSensitive(field(r,"current"),"time",cJSON_CreateString("2024-02-28T12:00"));
    cJSON_ReplaceItemInArray(dates,0,cJSON_CreateString("2024-02-28"));
    cJSON_ReplaceItemInArray(dates,1,cJSON_CreateString("2024-02-29"));
    cJSON_ReplaceItemInArray(dates,2,cJSON_CreateString("2024-03-01")); verify(r,true);
    r=document(); dates=field(field(r,"daily"),"time");
    cJSON_ReplaceItemInObjectCaseSensitive(field(r,"current"),"time",cJSON_CreateString("2025-02-28T12:00"));
    cJSON_ReplaceItemInArray(dates,0,cJSON_CreateString("2025-02-28"));
    cJSON_ReplaceItemInArray(dates,1,cJSON_CreateString("2025-02-29"));
    cJSON_ReplaceItemInArray(dates,2,cJSON_CreateString("2025-03-01")); verify(r,false);
    CHECK(hs_weather_coordinates_valid(-90000000,-180000000));
    CHECK(hs_weather_coordinates_valid(90000000,180000000));
    CHECK(!hs_weather_coordinates_valid(90000001,0));
    CHECK(!hs_weather_coordinates_valid(0,-180000001));
    CHECK(hs_weather_timezone_valid("Asia/Shanghai"));
    CHECK(hs_weather_timezone_valid("Etc/GMT+8"));
    CHECK(!hs_weather_timezone_valid("Asia/Shanghai&evil=1"));
    CHECK(!hs_weather_timezone_valid(""));
    CHECK(!hs_weather_timezone_valid(NULL));
    CHECK(strcmp(hs_weather_condition(0),"晴")==0);
    CHECK(strcmp(hs_weather_condition(99),"雷雨")==0);
    CHECK(strcmp(hs_weather_condition(4),"未知")==0);
    const char *sojson="{\"status\":200,\"time\":\"2026-11-12 12:40:08\",\"data\":{\"shidu\":\"51%\",\"wendu\":\"25\",\"forecast\":[{\"ymd\":\"2026-11-12\",\"high\":\"高温 26℃\",\"low\":\"低温 22℃\",\"type\":\"晴\",\"fl\":\"3级\"},{\"ymd\":\"2026-11-13\",\"high\":\"高温 26℃\",\"low\":\"低温 20℃\",\"type\":\"小雨\",\"fl\":\"2级\"},{\"ymd\":\"2026-11-14\",\"high\":\"高温 27℃\",\"low\":\"低温 21℃\",\"type\":\"多云\",\"fl\":\"2级\"}]}}";
    hs_weather_forecast_t fast;
    CHECK(hs_weather_parse_sojson(sojson,strlen(sojson),&fast));
    CHECK(fast.temperature_c==25);CHECK(fast.humidity==51);CHECK(fast.weather_code==0);
    CHECK(fast.wind_kmh==16);CHECK(!strcmp(fast.days[0].date,"2026-11-12"));
    CHECK(fast.days[0].maximum_c==26);CHECK(fast.days[1].weather_code==61);
    CHECK(fast.days[2].weather_code==2);CHECK(!strcmp(fast.observed_at,"2026-11-12T12:40"));
    CHECK(!hs_weather_parse_sojson("{}",2,&fast));
    const char *cn_fc="var fc={\"f0\":\"20261112110000\",\"f\":[{\"fi\":\"11/11\",\"fj\":\"昨天\",\"fa\":\"00\",\"fb\":\"01\",\"fc\":\"24\",\"fd\":\"13\",\"fk\":\"8\"},{\"fi\":\"11/12\",\"fj\":\"今天\",\"fa\":\"01\",\"fb\":\"01\",\"fc\":\"27\",\"fd\":\"17\",\"fk\":\"0\"},{\"fi\":\"11/13\",\"fj\":\"星期五\",\"fa\":\"08\",\"fb\":\"10\",\"fc\":\"25\",\"fd\":\"19\",\"fk\":\"12\"},{\"fi\":\"11/14\",\"fj\":\"星期六\",\"fa\":\"01\",\"fb\":\"01\",\"fc\":\"26\",\"fd\":\"19\",\"fk\":\"0\"}]}";
    const char *cn_sk="var dataSK={\"temp\":\"25.9\",\"SD\":\"51%\",\"WS\":\"1级\",\"weather\":\"晴\",\"weathercode\":\"d00\",\"time\":\"13:05\"}";
    hs_weather_forecast_t cn;
    CHECK(hs_weather_parse_cn(cn_fc,strlen(cn_fc),cn_sk,strlen(cn_sk),&cn));
    CHECK(cn.temperature_c>25.8 && cn.temperature_c<26);CHECK(cn.humidity==51);
    CHECK(cn.weather_code==0);CHECK(cn.wind_kmh==4);
    CHECK(!strcmp(cn.observed_at,"2026-11-12T13:05"));
    CHECK(!strcmp(cn.days[0].date,"2026-11-12"));CHECK(cn.days[0].maximum_c==27);
    CHECK(cn.days[0].weather_code==2);CHECK(cn.days[1].weather_code==63);
    CHECK(cn.days[1].rain_probability==12);CHECK(!strcmp(cn.days[2].date,"2026-11-14"));
    CHECK(!hs_weather_parse_cn("{}",2,"{}",2,&cn));
    free(fixture);
    printf("PASS: %d checks; malformed responses leave prior forecast unchanged.\n",checks);
    return 0;
}
