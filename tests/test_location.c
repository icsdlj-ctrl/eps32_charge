#include "hs_location.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static unsigned checks;
#define CHECK(v) do{checks++;if(!(v)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#v);exit(1);}}while(0)
static bool parse(const char *s,hs_location_t *out){return hs_location_parse(s,strlen(s),out);}
int main(void){
    hs_location_t out={0},sentinel;
    const char *ok="{\"success\":true,\"city\":\"San Jose\",\"latitude\":37.3393854,\"longitude\":-121.894959,\"timezone\":{\"id\":\"America/Los_Angeles\"}}";
    CHECK(parse(ok,&out));CHECK(out.latitude_e6==37339385);CHECK(out.longitude_e6==-121894959);CHECK(!strcmp(out.city,"San Jose"));CHECK(!strcmp(out.timezone,"America/Los_Angeles"));
    sentinel=out;
    const char *bad[]={"{}","{\"success\":false}","{\"success\":true,\"city\":\"\"}",
        "{\"success\":true,\"city\":\"X\",\"latitude\":91,\"longitude\":0,\"timezone\":{\"id\":\"UTC\"}}",
        "{\"success\":true,\"city\":\"X\",\"latitude\":0,\"longitude\":181,\"timezone\":{\"id\":\"UTC\"}}",
        "{\"success\":true,\"city\":\"X\",\"latitude\":\"37\",\"longitude\":0,\"timezone\":{\"id\":\"UTC\"}}",
        "{\"success\":true,\"city\":\"X\",\"latitude\":0,\"longitude\":0,\"timezone\":{\"id\":\"UTC&foo=1\"}}",
        "{\"success\":true,\"city\":\"X\\nY\",\"latitude\":0,\"longitude\":0,\"timezone\":{\"id\":\"UTC\"}}",
        "{\"success\":true,\"city\":\"X\",\"latitude\":0,\"longitude\":0,\"timezone\":{\"id\":\"UTC\"}}garbage"};
    for(unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);i++){CHECK(!parse(bad[i],&out));CHECK(!memcmp(&out,&sentinel,sizeof(out)));}
    CHECK(parse("{\"success\":true,\"city\":\"London\",\"latitude\":0,\"longitude\":0,\"timezone\":{\"id\":\"Europe/London\"}}",&out));
    CHECK(out.latitude_e6==0&&out.longitude_e6==0);CHECK(!strcmp(out.city,"London"));
    CHECK(parse("{\"success\":true,\"city\":\"珠海\",\"latitude\":22.27694,\"longitude\":113.56778,\"timezone\":{\"id\":\"Asia/Shanghai\"}}",&out));
    CHECK(!strcmp(out.city,"珠海"));CHECK(out.latitude_e6==22276940);CHECK(!strcmp(out.timezone,"Asia/Shanghai"));
    const char *geo="{\"results\":[{\"name\":\"珠海\",\"latitude\":22.27694,\"longitude\":113.56778,\"timezone\":\"Asia/Shanghai\"}]}";
    CHECK(hs_geocode_parse(geo,strlen(geo),&out));CHECK(!strcmp(out.city,"珠海"));CHECK(!strcmp(out.timezone,"Asia/Shanghai"));
    const char *empty_geo="{\"results\":[]}";
    CHECK(!hs_geocode_parse(empty_geo,strlen(empty_geo),&out));
    CHECK(!hs_geocode_parse("{}",2,&out));
    char deep[128];memset(deep,'[',20);memset(deep+20,']',20);CHECK(!hs_location_parse(deep,40,&out));
    CHECK(!hs_location_parse(ok,5000,&out));CHECK(!hs_location_parse(NULL,0,&out));
    const char *ipapi="{\"status\":\"success\",\"city\":\"Guangzhou\",\"lat\":23.1317,\"lon\":113.266,\"timezone\":\"Asia/Shanghai\"}";
    CHECK(hs_ip_parse(ipapi,strlen(ipapi),&out));
    CHECK(!strcmp(out.city,"Guangzhou"));CHECK(!strcmp(out.timezone,"Asia/Shanghai"));
    CHECK(out.latitude_e6==23131700);CHECK(out.longitude_e6==113266000);
    const char *ipfail="{\"status\":\"fail\",\"city\":\"Guangzhou\",\"lat\":1,\"lon\":1,\"timezone\":\"UTC\"}";
    CHECK(!hs_ip_parse(ipfail,strlen(ipfail),&out));
    printf("IP location parser: %u checks passed.\n",checks);return 0;
}
