#include "lwip/altcp_tcp.h"
#include "lwip/debug.h"
#include "lwip/mem.h"
#include "lwip/altcp_tls.h"
#include "lwip/init.h"
#include "lwip/tcp.h"
#include "lwip/dhcp.h"
#include "lwip/inet.h"
#include "xc3_usleep.h"
#include "mobotest.h"
#include "lwip/priv/tcp_priv.h"
#include "netif/xadapter.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lwip/http_client.h"
#include "xscutimer.h"
#include "xscugic.h"
#include "lwip.h"
#include "lwip/dns.h"

DOWNLOAD_DATA download_data;

void print_error(err_t err);
void hdmi_tick(int clean);
void print_hdmi_ln(int xpos, char *message, int line_inc);
void txrx_loop(void);
#include "fonts.h" // define sFONT struct
extern sFONT *Font;

void lwip_run(void)
{
   txrx_loop();
}
char url[500];
char accept[40];
char domain_name[300];
long int timeout_temp;
long int timeout_init;
httpc_connection_t conn_settings;
httpc_state_t *connection;
err_t RecvHttpHeaderCallback (httpc_state_t *connection, void *arg, struct pbuf *hdr, u16_t hdr_len, u32_t content_len);
void HttpClientResultCallback (void *arg, httpc_result_t httpc_result, u32_t rx_content_len, u32_t srv_res, err_t err);
void HttpClientResultBOOTjsonCallback (void *arg, httpc_result_t httpc_result, u32_t rx_content_len, u32_t srv_res, err_t err);
err_t RecvBOOTbinCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err);
err_t RecvBOOTbinjsonCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err);
err_t RecvVersionCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err);
err_t RecvVersionScsiRomCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err);
err_t RecvVersionJedCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err);
err_t RecvScsiRomCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err);
err_t RecvJedCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err);
err_t RecvJsonCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err);

ip_addr_t google_dnsserver;
extern server_t server;

#include "lwip/dns.h"
char version_string[5000];
static uint32_t version_recv_len=0;   // how much of version.txt has been received
char version_string_export[50];
char version_scsirom_string_export[50];
char version_jed_string_export[50];
volatile int received=0;
struct netif *netif;
volatile int TcpFastTmrFlag = 0;
volatile int TcpSlowTmrFlag = 0;
void dhcp_fine_tmr();
void dhcp_coarse_tmr();
#define PLATFORM_EMAC_BASEADDR XPAR_XEMACPS_0_BASEADDR
volatile int dhcp_timoutcntr = 24;
#define INTC_DEVICE_ID         XPAR_SCUGIC_SINGLE_DEVICE_ID
#define TIMER_DEVICE_ID        XPAR_SCUTIMER_DEVICE_ID
#define INTC_BASE_ADDR         XPAR_SCUGIC_0_CPU_BASEADDR
#define INTC_DIST_BASE_ADDR    XPAR_SCUGIC_0_DIST_BASEADDR
#define TIMER_IRPT_INTR        XPAR_SCUTIMER_INTR
#define RESET_RX_CNTR_LIMIT    400

#define HTTP_PORT 80
#define HTTPS_PORT 443
#if LWIP_ALTCP_TLS == 0
#define PORT HTTP_PORT
#else
#define PORT HTTPS_PORT
#endif

struct netif server_netif;
void printAppHeader(int port)
{
   char message[300];
   sprintf(message,"TFTP server is running on port %d", port);
   print_hdmi_ln(0,message,1);
   printf("%s\n",message);
   sprintf(message,"Connect to this address on your TFTP application: %s", inet_ntoa(server_netif.ip_addr));
   print_hdmi_ln(0,message,1);
   printf("%s\n",message);
}
uint32_t miliseconds=0;
u32_t sys_now(void)
{
   return(miliseconds);
}
void sys_check_timeouts(void);
void txrx_loop(void)
{
   if (TcpFastTmrFlag) {
      tcp_fasttmr();
      TcpFastTmrFlag = 0;
   }
   if (TcpSlowTmrFlag) {
      tcp_slowtmr();
      TcpSlowTmrFlag = 0;
   }
   xemacif_input(netif);
   sys_check_timeouts();
}
static int ResetRxCntr = 0;

void timer_callback(XScuTimer * TimerInstance)
{
   /* we need to call tcp_fasttmr & tcp_slowtmr at intervals specified
    * by lwIP. It is not important that the timing is absoluetly accurate.
    */
   miliseconds+=250;
   static int odd = 1;
#if LWIP_DHCP==1
   static int dhcp_timer = 0;
#endif
   TcpFastTmrFlag = 1;

   odd = !odd;
#ifndef USE_SOFTETH_ON_ZYNQ
   ResetRxCntr++;
#endif
   if (odd) {
      TcpSlowTmrFlag = 1;
#if LWIP_DHCP==1
      dhcp_timer++;
      dhcp_timoutcntr--;
      dhcp_fine_tmr();
      if (dhcp_timer >= 120) {
         dhcp_coarse_tmr();
         dhcp_timer = 0;
      }
#endif
   }

   /* For providing an SW alternative for the SI #692601. Under heavy
    * Rx traffic if at some point the Rx path becomes unresponsive, the
    * following API call will ensures a SW reset of the Rx path. The
    * API xemacpsif_resetrx_on_no_rxdata is called every 100 milliseconds.
    * This ensures that if the above HW bug is hit, in the worst case,
    * the Rx path cannot become unresponsive for more than 100
    * milliseconds.
    */
#ifndef USE_SOFTETH_ON_ZYNQ
   if (ResetRxCntr >= RESET_RX_CNTR_LIMIT) {
      xemacpsif_resetrx_on_no_rxdata(&server_netif);
      ResetRxCntr = 0;
   }
#endif
   XScuTimer_ClearInterruptStatus(TimerInstance);
}
static XScuTimer TimerInstance={.IsReady=-1};

void platform_setup_timer(void)
{
   int Status = XST_SUCCESS;
   XScuTimer_Config *ConfigPtr;
   int TimerLoadValue = 0;

   if((long int)TimerInstance.IsReady==-1)
   {
      ConfigPtr = XScuTimer_LookupConfig(TIMER_DEVICE_ID);
      Status = XScuTimer_CfgInitialize(&TimerInstance, ConfigPtr,
            ConfigPtr->BaseAddr);
      if (Status != XST_SUCCESS) {

         printf("In %s: Scutimer Cfg initialization failed...\n",
               __func__);
         return;
      }

      Status = XScuTimer_SelfTest(&TimerInstance);
      if (Status != XST_SUCCESS) {
         printf("In %s: Scutimer Self test failed...\n",
               __func__);
         return;

      }

      XScuTimer_EnableAutoReload(&TimerInstance);
      /*
       * Set for 250 milli seconds timeout.
       */
       // XPAR_CPU_CORTEXA9_0_CPU_CLK_FREQ_HZ
extern unsigned int _cpufreq;
      TimerLoadValue = _cpufreq * 1000000L / 8;

      XScuTimer_LoadTimer(&TimerInstance, TimerLoadValue);
   }
   return;
}

void platform_setup_interrupts(void)
{
   Xil_ExceptionInit();

   XScuGic_DeviceInitialize(INTC_DEVICE_ID);

   /*
    * Connect the interrupt controller interrupt handler to the hardware
    * interrupt handling logic in the processor.
    */
   Xil_ExceptionRegisterHandler(XIL_EXCEPTION_ID_IRQ_INT,
         (Xil_ExceptionHandler)XScuGic_DeviceInterruptHandler,
         (void *)INTC_DEVICE_ID);
   /*
    * Connect the device driver handler that will be called when an
    * interrupt for the device occurs, the handler defined above performs
    * the specific interrupt processing for the device.
    */
   XScuGic_RegisterHandler(INTC_BASE_ADDR, TIMER_IRPT_INTR,
         (Xil_ExceptionHandler)timer_callback,
         (void *)&TimerInstance);
   /*
    * Enable the interrupt for scu timer.
    */
   XScuGic_EnableIntr(INTC_DIST_BASE_ADDR, TIMER_IRPT_INTR);

   return;
}
void platform_enable_interrupts()
{
   /*
    * Enable non-critical exceptions.
    */
   Xil_ExceptionEnableMask(XIL_EXCEPTION_IRQ);
   XScuTimer_EnableInterrupt(&TimerInstance);
   XScuTimer_Start(&TimerInstance);
   return;
}
#define DEFAULT_IP_ADDRESS	"192.168.1.10"
#define DEFAULT_IP_MASK		"255.255.255.0"
#define DEFAULT_GW_ADDRESS	"192.168.1.1"

static void assign_default_ip(ip_addr_t *ip, ip_addr_t *mask, ip_addr_t *gw)
{
   int err;

   printf("Configuring default IP %s \n", DEFAULT_IP_ADDRESS);

   err = inet_aton(DEFAULT_IP_ADDRESS, ip);
   if (!err)
      printf("Invalid default IP address: %d\n", err);

   err = inet_aton(DEFAULT_IP_MASK, mask);
   if (!err)
      printf("Invalid default IP MASK: %d\n", err);

   err = inet_aton(DEFAULT_GW_ADDRESS, gw);
   if (!err)
      printf("Invalid default gateway address: %d\n", err);
}
extern uint8_t EmacPsMAC[6];
extern char ip_address[30];
int z3660_lwip_connect(void)
{
   netif = &server_netif;

   platform_setup_timer();
   platform_setup_interrupts();
   xc3_usleep(1000000);
   lwip_init();
   if (!xemac_add(netif, NULL, NULL, NULL, EmacPsMAC,
         PLATFORM_EMAC_BASEADDR)) {
      printf("Error adding N/W interface\n");
      return 0;
   }

   printf("Mac address: %02X:%02X:%02X:%02X:%02X:%02X\n",
         EmacPsMAC[0],EmacPsMAC[1],EmacPsMAC[2],
         EmacPsMAC[3],EmacPsMAC[4],EmacPsMAC[5]);

   netif_set_default(netif);
   platform_enable_interrupts();
   netif_set_up(netif);

   dhcp_start(netif);
   dhcp_timoutcntr = 24;
   while (((netif->ip_addr.addr) == 0) && (dhcp_timoutcntr > 0))
      xemacif_input(netif);

   if (dhcp_timoutcntr <= 0) {
      if ((netif->ip_addr.addr) == 0) {
         printf("ERROR: DHCP request timed out\n");
         assign_default_ip(&(netif->ip_addr),
               &(netif->netmask), &(netif->gw));
         return(0);
      }
   }
   snprintf(ip_address,20,ipaddr_ntoa(&netif->ip_addr));
   char message[100];
   sprintf(message,"IP Address : %s", ip_address);
   Font->TextColor=0x0000FFFF; // cyan color
   print_hdmi_ln(0,message,1);
   Font->TextColor=0x00FFFFFF; // white color, the default color
   printf("\e[36m%s\e[0m\n",message); // cyan on the serial console too
   return(1);
}
#define TIMEOUTS_USTEPS 100 // 10 us steps
#define TIMEOUTS 5   // 5 seconds
#define TIMEOUTS_TOTAL_US ((TIMEOUTS*1000000L)/TIMEOUTS_USTEPS)
#define TIMEOUTS_1S_US ((1*1000000L)/TIMEOUTS_USTEPS)
void dns_setserver(u8_t numdns, const ip_addr_t *dnsserver);
int z3660_lwip_get(char * file, int alfa, void* callback,long int timeout, int get_json)
{
   conn_settings.use_proxy = 0;
   conn_settings.headers_done_fn = RecvHttpHeaderCallback;
   conn_settings.result_fn = HttpClientResultCallback;
   version_recv_len=0;
   version_string[0]=0;
   download_data.IncomingBytes = 0;
   download_data.PacketCnt = 0;
   err_t error;
   received=0;

   if(server==SHANSHE_SERVER)
   {
      strcpy(domain_name, "shanshe.mooo.com");
      sprintf(url,"/z3660/%s%s",alfa?"alfa/":"",file);
      sprintf(accept,"*/*");
      get_json=0;
   }
   else //if(server==GITHUB_SERVER)
   {
// https://api.github.com/repos/shanshe/Z3660/contents/update_system_files/alfa/BOOT.BIN
      strcpy(domain_name, "api.github.com");
      sprintf(url,"/repos/shanshe/Z3660/contents/update_system_files/%s%s",alfa?"alfa/":"",file);

// https://raw.githubusercontent.com/shanshe/Z3660/main/update_system_files/alfa/BOOT.BIN
//      strcpy(domain_name, "raw.githubusercontent.com"); // This doesn't respond...
//      sprintf(url,"/shanshe/Z3660/main/update_system_files/%s%s",alfa?"alfa/":"",file);
      if(get_json)
         sprintf(accept,"application/json");
      else
         sprintf(accept,"application/vnd.github.v3.raw");
   }
//   char message[600];
//   sprintf(message,"url: https://%s%s",domain_name,url);
//   print_hdmi_ln(0,message,1);
//   printf("%s\n",message);

   google_dnsserver.addr=0x08080808;
   dns_setserver(0, &google_dnsserver);
   error = httpc_get_file_dns(domain_name, PORT, url, accept, &conn_settings,
         callback, NULL, &connection);
   timeout_temp=timeout;
   timeout_init=timeout;
   if(error==ERR_OK)
   {
      while((received==0) && (timeout_temp>0))
      {
         timeout_temp--;
         txrx_loop(); // it executes at a rate of 250 and 500 ms
         if((timeout_temp%TIMEOUTS_1S_US)==0)
            hdmi_tick(0); // 0 = roll the bar
         xc3_usleep(TIMEOUTS_USTEPS);

      }
      if((received==0) && (timeout_temp==0))
      {
//         printf("\nTimeout\n");
         hdmi_tick(2); // 2 = timeout
         return(0);
      }
      else
      {
         hdmi_tick(1); // 1 = clean
         if(get_json)
            goto getjson;
         return(1);
      }
   }
   else
   {
      char message[50];
      sprintf(message,"Error httpc_get_file_dns %d",error);
      print_hdmi_ln(0,message,1);
//      printf("%s\n",message);
      print_error(error);
   }

   return(0);
getjson:
// "git_url": "https://api.github.com/
//printf("%s\n",DATA);
   ;
   char *data=strstr((char *)DATA,"git_url");
   if(data!=NULL)
   {
      data=data+8;
      data=strstr(data,"https://api.github.com/");
      if(data!=NULL)
      {
         data=data+22;
         char *end=strstr(data,"\"");
         end[0]=0;
         sprintf(url,"%s",data);
         sprintf(accept,"application/vnd.github.raw");
//         printf("url %s\n",url);
      }
      else
      {
         printf("\" not found!!!\n");
         return(0);
      }
   }
   else
   {
      printf("git_url not found!!!\n");
      return(0);
   }

   char message[600];
   sprintf(message,"url: https://%s%s",domain_name,url);
   print_hdmi_ln(0,message,1);
   printf("%s\n",message);

   download_data.IncomingBytes = 0;
   download_data.PacketCnt = 0;
   received=0;
   conn_settings.result_fn = HttpClientResultCallback;

   google_dnsserver.addr=0x08080808;
   dns_setserver(0, &google_dnsserver);
   // The blob is requested with "Accept: application/vnd.github.raw", so the body
   // is the raw file: receive it until filesize is reached and close there.
   error = httpc_get_file_dns(domain_name, PORT, url, accept, &conn_settings,
         RecvBOOTbinCallback, NULL, &connection);
   timeout_temp=timeout;
   timeout_init=timeout;
   if(error==ERR_OK)
   {
      while((received==0) && (timeout_temp>0))
      {
         timeout_temp--;
         txrx_loop(); // it executes at a rate of 250 and 500 ms
         if((timeout_temp%TIMEOUTS_1S_US)==0)
            hdmi_tick(0); // 0 = roll the bar
         xc3_usleep(TIMEOUTS_USTEPS);

      }
      if((received==0) && (timeout_temp==0))
      {
//         printf("\nTimeout\n");
         hdmi_tick(2); // 2 = timeout
         return(0);
      }
      else
      {
         hdmi_tick(1); // 1 = clean
         return(1);
      }
   }
   else
   {
      char message[50];
      sprintf(message,"Error httpc_get_file_dns %d",error);
      print_hdmi_ln(0,message,1);
//      printf("%s\n",message);
      print_error(error);
   }
   return(0);
}
int lwip_get_update_version(char* file,int alfa)
{
   return(z3660_lwip_get(file, alfa, RecvVersionCallback, TIMEOUTS_TOTAL_US, 0)); // timeout 5 seconds
}
int lwip_get_update_version_scsirom(char* file,int alfa)
{
   return(z3660_lwip_get(file, alfa, RecvVersionScsiRomCallback, TIMEOUTS_TOTAL_US, 0)); // timeout 5 seconds
}
int lwip_get_update_version_jed(char* file,int alfa)
{
   return(z3660_lwip_get(file, alfa, RecvVersionJedCallback, TIMEOUTS_TOTAL_US, 0)); // timeout 5 seconds
}
int lwip_get_update(char *file,int alfa)
{
   if(server==SHANSHE_SERVER)
      return(z3660_lwip_get(file, alfa, RecvBOOTbinCallback, TIMEOUTS_TOTAL_US*20/5, 0)); // timeout 20 seconds
   else
      return(z3660_lwip_get(file, alfa, RecvJsonCallback, TIMEOUTS_TOTAL_US*20/5, 1)); // timeout 20 seconds
}
int lwip_get_update_scsirom(char *file,int alfa)
{
   return(z3660_lwip_get(file, alfa, RecvScsiRomCallback, TIMEOUTS_TOTAL_US, 0)); // timeout 5 seconds
}
int lwip_get_update_jed(char *file,int alfa)
{
   return(z3660_lwip_get(file, alfa, RecvJedCallback, TIMEOUTS_TOTAL_US, 0)); // timeout 5 seconds
}

err_t RecvHttpHeaderCallback (httpc_state_t *connection, void *arg, struct pbuf *hdr, u16_t hdr_len, u32_t content_len) {
   (void)connection;
   (void)arg;
   (void)hdr;
   (void)hdr_len;
   (void)content_len;
//   printf("RecvHttpHeaderCallback has been called at: %u\n", 0);//GetUpTimeMs());
//   printf("\n----cut here-------\n%s\n----cut here-------\n",(char *)hdr->payload);
   return ERR_OK;
}
void HttpClientResultCallback (void *arg, httpc_result_t httpc_result, u32_t rx_content_len, u32_t srv_res, err_t err) {
   (void)arg;
   (void)srv_res;
   (void)err;
   const char str_table[][60]={
         "HTTPC_RESULT_OK",
         "HTTPC_RESULT_ERR_UNKNOWN",
         "Connection to server failed",
         "Failed to resolve server hostname",
         "Connection unexpectedly closed by remote server",
         "Connection timed out (server didn't respond in time)",
         "Server responded with an error code",
         "Local memory error",
         "Local abort",
         "Content length mismatch"
   };
//   printf("HttpClientResultCallback has been called at: %u\n", 0);//GetUpTimeMs());
   printf("httpc_result: %u %s\n", httpc_result, str_table[httpc_result]);
   printf("received number of bytes: %u\n", rx_content_len);
}

// GitHub returns the file base64 encoded inside the "content" string of the
// blob JSON ("content": "<base64>"), split in lines of 60 characters. This
// parser decodes it straight from the received stream, so what ends up in
// DATA is the raw file (BOOT.BIN). Blanks between the colon and the data are
// accepted, as the JSON is pretty printed.
typedef struct {
    uint8_t quad[4];    // pending base64 characters
    uint8_t quad_cnt;
    uint8_t in_string;  // 1 while inside the "content" JSON string
    uint8_t escaped;    // previous character was a backslash
    uint8_t key_match;  // characters of "content": already matched
    uint8_t after_key;  // key matched, waiting for the value to open
} blob_json_parser_t;
blob_json_parser_t BJSON;

void blob_json_parser_init(blob_json_parser_t *p)
{
   p->quad_cnt = 0;
   p->in_string = 0;
   p->escaped = 0;
   p->key_match = 0;
   p->after_key = 0;
}

static int8_t base64_value(char c)
{
   if(c>='A' && c<='Z') return(c-'A');
   if(c>='a' && c<='z') return(c-'a'+26);
   if(c>='0' && c<='9') return(c-'0'+52);
   if(c=='+') return(62);
   if(c=='/') return(63);
   return(-1);
}

// Returns the number of decoded bytes appended to outbuf, or -1 if the
// buffer would overflow.
long int blob_json_feed(blob_json_parser_t *p, const uint8_t *input, long int input_len, uint8_t *outbuf, long int outbuf_len)
{
   static const char content_key[] = "\"content\":";
   long int out_pos = 0;

   for(long int i=0;i<input_len;i++)
   {
      char c=(char)input[i];

      if(p->in_string==0)
      {
         if(p->after_key)
         {
            if(c=='"') // between the colon and this quote there are only JSON blanks
            {
               p->after_key=0;
               p->in_string=1;
            }
            continue;
         }
         if(p->escaped)
         {
            p->escaped=0; // the key is only matched on literal characters
            continue;
         }
         if(c=='\\')
         {
            p->escaped=1;
            continue;
         }
         if(c==content_key[p->key_match])
         {
            p->key_match++;
            if(content_key[p->key_match]==0) // "content": matched, the value comes next
            {
               p->key_match=0;
               p->after_key=1;
            }
         }
         else
         {
            // the key may be indented, so skip the blanks before it and restart the match
            p->key_match=(c==content_key[0])?1:0;
         }
         continue;
      }

      if(p->escaped)
      {
         p->escaped=0;
         continue;
      }
      if(c=='\\')
      {
         p->escaped=1;
         continue;
      }
      if(c=='"')
      {
         p->in_string=0;
         continue;
      }

      int8_t v=base64_value(c);
      if(v<0)
         continue; // JSON pretty printing: spaces, \n and \t between the lines

      p->quad[p->quad_cnt++]=(uint8_t)v;
      if(p->quad_cnt==4)
      {
         if(out_pos+3>outbuf_len)
            return(-1);
         outbuf[out_pos++]=(uint8_t)((p->quad[0]<<2)|(p->quad[1]>>4));
         outbuf[out_pos++]=(uint8_t)((p->quad[1]<<4)|(p->quad[2]>>2));
         outbuf[out_pos++]=(uint8_t)((p->quad[2]<<6)|p->quad[3]);
         p->quad_cnt=0;
      }
   }
   return(out_pos);
}

// Flushes the last (padded) base64 group once the JSON string has been closed.
long int blob_json_feed_flush(blob_json_parser_t *p, uint8_t *outbuf, long int outbuf_len)
{
   long int out_pos=0;

   if(p->in_string==0 && p->escaped==0 && p->quad_cnt>=2)
   {
      if(p->quad_cnt==2)
      {
         if(out_pos+1>outbuf_len)
            return(-1);
         outbuf[out_pos++]=(uint8_t)((p->quad[0]<<2)|(p->quad[1]>>4));
      }
      else // 3 characters left -> 2 bytes
      {
         if(out_pos+2>outbuf_len)
            return(-1);
         outbuf[out_pos++]=(uint8_t)((p->quad[0]<<2)|(p->quad[1]>>4));
         outbuf[out_pos++]=(uint8_t)((p->quad[1]<<4)|(p->quad[2]>>2));
      }
   }
   p->quad_cnt=0;
   return(out_pos);
}

void HttpClientResultBOOTjsonCallback (void *arg, httpc_result_t httpc_result, u32_t rx_content_len, u32_t srv_res, err_t err) {
   (void)arg;
   (void)httpc_result;
   (void)srv_res;
   (void)err;
   if(rx_content_len >= download_data.filesize && download_data.filesize>0)
   {
      // The received body is the blob JSON, so it is always bigger than the
      // file it carries ("content" is base64, plus the JSON framing).
      printf("\nIncoming bytes (%ld) filesize (%ld)\n", download_data.IncomingBytes, download_data.filesize);
      uint8_t *DATA2=malloc(download_data.filesize);
      blob_json_parser_init(&BJSON);
      long int ret=blob_json_feed(&BJSON,DATA,download_data.IncomingBytes,DATA2,download_data.filesize);
      if(ret>=0)
         ret+=blob_json_feed_flush(&BJSON,DATA2+ret,download_data.filesize-ret);
      printf("JSON base64 decoded %ld bytes of %ld\n",ret,download_data.filesize);
      if(ret!=(int32_t)download_data.filesize)
      {
         printf("ret != download_data.filesize %ld != %ld\n",ret,download_data.filesize);
         free(DATA2);
         download_data.IncomingBytes = 0;
         download_data.PacketCnt = 0;
         received=1;
         return;
      }
      memcpy(DATA,DATA2,download_data.filesize);
      free(DATA2);

      download_data.IncomingBytes = 0;
      download_data.PacketCnt = 0;
      received=1;
   }
}


void print_error(err_t err)
{
   switch(err)
   {
   case ERR_MEM:
      printf("Out of memory error\n");
      break;
   case ERR_BUF:
      printf("Buffer error\n");
      break;
   case ERR_TIMEOUT:
      printf("Timeout\n");
      break;
   case ERR_RTE:
      printf("Routing problem\n");
      break;
   case ERR_INPROGRESS:
      printf("Operation in progress\n");
      break;
   case ERR_VAL:
      printf("Illegal value\n");
      break;
   case ERR_WOULDBLOCK:
      printf("Operation would block\n");
      break;
   case ERR_USE:
      printf("Address in use\n");
      break;
   case ERR_ALREADY:
      printf("Already connecting\n");
      break;
   case ERR_ISCONN:
      printf("Conn already established\n");
      break;
   case ERR_CONN:
      printf("Not connected\n");
      break;
   case ERR_IF:
      printf("Low-level netif error\n");
      break;
   case ERR_ABRT:
      printf("Connection aborted\n");
      break;
   case ERR_RST:
      printf("Connection reset\n");
      break;
   case ERR_CLSD:
      printf("Connection closed\n");
      break;
   case ERR_ARG:
      printf("Illegal argument\n");
      break;
   default:
      printf("Error %d not defined\n",err);
      break;
   }
}

uint8_t *DATA;

// lwIP's http_client does not decode "Transfer-Encoding: chunked" (there is no
// chunk handling in http_client.c), so the body arrives with its framing:

//   8000\r\n<32768 bytes>\r\n8000\r\n<32768 bytes>\r\n...\r\n0\r\n\r\n

// GitHub answers the blob request that way, so the receiver has to strip the
// framing or the file ends up shifted (the checksum can never match).
typedef struct {
   uint8_t  state;       // 0=size line, 1=chunk data, 2=CRLF after a chunk, 3=done
   uint8_t  size_len;
   char     size_line[16];
   uint32_t chunk_left;  // bytes still to read from the current chunk
} chunk_dec_t;
static chunk_dec_t chunk_dec;
static uint8_t chunked_body;  // 1 when the current answer is chunked

static void chunk_dec_reset(uint8_t chunked)
{
   chunk_dec.state=0;
   chunk_dec.size_len=0;
   chunk_dec.chunk_left=0;
   chunked_body=chunked;
}

// Looks like the start of a chunk header ("<hex size>\r\n")?
static int looks_chunked(const uint8_t *b, uint32_t len)
{
   uint32_t n=0;
   if(len<3) return(0);
   while(n<8 && n<len && ((b[n]>='0' && b[n]<='9') ||
                          (b[n]>='a' && b[n]<='f') ||
                          (b[n]>='A' && b[n]<='F')))
      n++;
   if(n==0) return(0);
   return((n+1<len) && b[n]=='\r' && b[n+1]=='\n');
}

// Decodes the byte range [in,in+in_len) into out (cap out_cap), returns the
// number of decoded bytes written. Sets dec->state to 3 at the last chunk.
static uint32_t chunk_dec_feed(chunk_dec_t *d, const uint8_t *in, uint32_t in_len,
                              uint8_t *out, uint32_t out_cap)
{
   uint32_t i=0, w=0;

   while(i<in_len)
   {
      if(d->state==0) // chunk size line, terminated by \n
      {
         char c=(char)in[i++];
         if(c=='\r') continue;
         if(c=='\n')
         {
            d->size_line[d->size_len]=0;
            d->chunk_left=(uint32_t)strtoul(d->size_line,NULL,16);
            d->size_len=0;
            if(d->chunk_left==0)
            {
               d->state=3;
               break;
            }
            d->state=1;
            continue;
         }
         if(d->size_len<sizeof(d->size_line)-1)
            d->size_line[d->size_len++]=c;
         continue;
      }
      if(d->state==1) // chunk data
      {
         uint32_t n=in_len-i;
         if(n>d->chunk_left) n=d->chunk_left;
         if(n>out_cap-w) n=out_cap-w;
         if(n==0) break; // no room left: the caller stops the transfer
         memcpy(out+w,in+i,n);
         w+=n; i+=n;
         d->chunk_left-=n;
         if(d->chunk_left==0) d->state=2;
         continue;
      }
      if(d->state==2) // CRLF after the chunk data
      {
         char c=(char)in[i++];
         if(c=='\r') continue;
         if(c=='\n') d->state=0;
         else d->state=0; // tolerate a missing CRLF
         continue;
      }
      break; // state 3: done
   }
   return(w);
}

err_t genericRecvCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err, uint32_t filesize) {
   (void)arg;
   if(err!=ERR_OK) print_error(err);
   if (p == NULL) {
      printf("pbuf==NULL TCP packet has arrived\n");
   } else {
      timeout_temp=timeout_init;
      hdmi_tick(0); // 0 = roll the bar
      // First packet of a transfer: is the body chunked? (GitHub answers the
      // blob request with "Transfer-Encoding: chunked", which lwIP does not
      // decode, so the framing has to be stripped here.)
      if(download_data.PacketCnt==0 && download_data.IncomingBytes==0)
         chunk_dec_reset(looks_chunked((const uint8_t *)p->payload,p->len));
      // Never copy past the end of the file, and walk the whole pbuf chain.
      {
         struct pbuf *q;
         uint32_t room=filesize-download_data.IncomingBytes;
         for(q=p;q!=NULL && room>0;q=q->next)
         {
            if(chunked_body)
            {
               uint32_t w=chunk_dec_feed(&chunk_dec,(const uint8_t *)q->payload,q->len,
                                         &DATA[download_data.IncomingBytes],room);
               download_data.IncomingBytes+=w;
               room-=w;
            }
            else
            {
               uint32_t n=q->len;
               if(n>room) n=room;
               memcpy(&DATA[download_data.IncomingBytes], q->payload, n);
               download_data.IncomingBytes+=n;
               room-=n;
            }
         }
      }
      download_data.PacketCnt++;

      // If GitHub answers with an error document instead of the file, say so:
      // the unauthenticated API quota (60 requests/hour) is easy to exhaust.
      if(download_data.PacketCnt==1)
      {
         if(strstr((char *)DATA,"rate limit")!=NULL || strstr((char *)DATA,"\"message\"")!=NULL)
         {
            printf("\nGitHub API error: %.160s\n",(char *)DATA);
            download_data.IncomingBytes = 0;
            download_data.PacketCnt = 0;
            received=1;
            return altcp_close(tpcb);
         }
      }

      if(download_data.PacketCnt%2==0 || download_data.IncomingBytes>filesize-5000)
         printf("Total length %ld bytes     \r", download_data.IncomingBytes);

      altcp_recved(tpcb, p->tot_len);
      pbuf_free(p);

      if (download_data.IncomingBytes >= filesize) {
         printf("\nIncoming bytes (%ld) >= filesize (%ld)\n", download_data.IncomingBytes, filesize);
         printf("Last packed received -> closing the tcp connection...\n");
         download_data.IncomingBytes = 0;
         download_data.PacketCnt = 0;
         received=1;
         return altcp_close(tpcb);
      }
   }
   return ERR_OK;
}
err_t RecvBOOTbinjsonCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err) {
   (void)arg;
   if(err!=ERR_OK) print_error(err);
   if (p == NULL) {
      printf("pbuf==NULL TCP packet has arrived\n");
   } else {
      timeout_temp=timeout_init;
      hdmi_tick(0); // 0 = roll the bar
      memcpy(&DATA[download_data.IncomingBytes], p->payload, p->len);
      download_data.IncomingBytes = download_data.IncomingBytes + p->len;
      download_data.PacketCnt++;
      if(download_data.PacketCnt==1) // remember where the base64 payload starts
      {
         char *content=strstr((char *)DATA,"\"content\":");
         download_data.json_header_len=(content==NULL)?download_data.IncomingBytes
                                                      :(uint32_t)(content-(char *)DATA);
         printf("\n");
      }
      printf("Total length %ld bytes     \r", download_data.IncomingBytes);

      altcp_recved(tpcb, p->tot_len);
      pbuf_free(p);

      if(download_data.IncomingBytes>=download_data.max_json_len)
      {
         printf("\nReceived %ld bytes, bigger than the buffer (%ld)\n",
                download_data.IncomingBytes,download_data.max_json_len);
         download_data.IncomingBytes = 0;
         download_data.PacketCnt = 0;
         received=1;
         return altcp_close(tpcb);
      }
      // continue to download the rest of data. Finish on timeout
   }
   return ERR_OK;
}
err_t RecvBOOTbinCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err) {
   return(genericRecvCallback(arg,tpcb,p,err,download_data.filesize));
}
err_t RecvScsiRomCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err) {
   return(genericRecvCallback(arg,tpcb,p,err,download_data.filesize_scsirom));
}
err_t RecvJedCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err) {
   return(genericRecvCallback(arg,tpcb,p,err,download_data.filesize_jed));
}

uint32_t hextoi(char *str);

// version.txt is a tiny text file, but it may arrive split over several pbufs.
// Accumulate the whole body and parse it only once the last field shows up,
// otherwise "length=" or "checksum32=" can be read from a truncated buffer.
err_t genericRecvVersionCallback(uint32_t *filesize,uint32_t *checksum32,char *ver_string_export,void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err) {
   (void)arg;
   if(err!=ERR_OK) print_error(err);
   if (p == NULL) {
      printf("pbuf==NULL TCP packet has arrived\n");
   } else {
      timeout_temp=timeout_init;
      hdmi_tick(0); // 0 = roll the bar

      // Always append: the answer may arrive in several independent pbufs
      // (each one with tot_len==len), so overwriting from byte 0 would lose
      // the beginning of the text and "version=" would no longer be the first
      // word. This used to corrupt the parse for version.txt.
      {
         struct pbuf *q;
         uint32_t off=0;
         for(q=p;q!=NULL && version_recv_len+off<sizeof(version_string)-1;q=q->next)
         {
            uint32_t n=q->len;
            if(version_recv_len+off+n>sizeof(version_string)-1)
               n=sizeof(version_string)-1-(version_recv_len+off);
            memcpy(&version_string[version_recv_len+off], q->payload, n);
            off+=n;
         }
         version_recv_len+=off;
      }
      version_string[version_recv_len]=0;

      altcp_recved(tpcb, p->tot_len);
      pbuf_free(p);

      char *version=strstr(version_string,"version=");
      if(version!=NULL && version==version_string) // version is in the downloaded text, and also is the first word
      {
         // The value of checksum32 is 8 hex digits (the server writes %08lX).
         // The key "checksum32=" can be complete while its value is still on the
         // way, so wait for the digits: parsing a half received value gave
         // hextoi("B2") = 178 instead of B2346DD8.
         char *pck=strstr(version_string,"checksum32=");
         if(pck==NULL)
            return ERR_OK; // still incomplete: keep accumulating
         char *pval=pck+11;
         int digits=0;
         while(digits<8 &&
               ((pval[digits]>='0' && pval[digits]<='9') ||
                (pval[digits]>='A' && pval[digits]<='F') ||
                (pval[digits]>='a' && pval[digits]<='f')))
            digits++;
         if(digits<8 && pval[digits]!='\r' && pval[digits]!='\n')
            return ERR_OK; // value not complete yet

         version=version_string+8;
         char *plen=strchr(version_string,'\r');
         *plen=0;
         printf("Version: %s\n", version);
         strcpy(ver_string_export,version);
         *plen='\r';
         plen=strstr(version_string,"length=");
         char *pcheck=strchr(plen,'\r');
         *pcheck=0;
         *filesize=atoi(plen+7);
         printf("File size: %ld\n",*filesize);
         *pcheck='\r';
         pcheck=pck;
         char *last=strchr(pcheck,'\r');
         if(last!=NULL) *last=0;
         *checksum32=hextoi(pcheck+11);
         printf("Checksum-32: %lu (%08lX)\n",*checksum32,*checksum32);

         received=1;
      }
      else if(strstr(version_string,"API rate limit exceeded")!=NULL ||
              strstr(version_string,"\"message\"")!=NULL ||
              strstr(version_string,"rate limit")!=NULL)
      {
         // GitHub answered with an error document (usually the unauthenticated
         // 60 requests/hour quota). Say so instead of blaming the server.
         printf("GitHub API error: %.160s\n",version_string);
         received=1;
      }
      else
      {
         printf("The update server may be down.\nPlease let us know about this on the z3660 discord channel.\n");
         received=1;
      }
      return altcp_close(tpcb);
   }
   return ERR_OK;
}
err_t RecvVersionCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err) {
   return (genericRecvVersionCallback(&download_data.filesize,&download_data.checksum32,version_string_export,arg, tpcb, p, err));
}
err_t RecvVersionScsiRomCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err) {
   return (genericRecvVersionCallback(&download_data.filesize_scsirom,&download_data.checksum32_scsirom,version_scsirom_string_export,arg, tpcb, p, err));
}
err_t RecvVersionJedCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err) {
   return (genericRecvVersionCallback(&download_data.filesize_jed,&download_data.checksum32_jed,version_jed_string_export,arg, tpcb, p, err));
}

err_t genericRecvJsonCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err) {
   (void)arg;
   if(err!=ERR_OK) print_error(err);
   if (p == NULL) {
      printf("pbuf==NULL TCP packet has arrived\n");
   } else {
//      printf("Packet received\n");
      hdmi_tick(0); // 0 = roll the bar
      memcpy(&DATA[download_data.IncomingBytes], p->payload, p->len);
      download_data.IncomingBytes = download_data.IncomingBytes + p->len;
      char *data=strstr((char *)DATA,"_links");
      if(data)
      {
         DATA[download_data.IncomingBytes]=0;
         altcp_recved(tpcb, p->tot_len);
         pbuf_free(p);
         received=1;
         return altcp_close(tpcb);
      }
   }
   return ERR_OK;
}
err_t RecvJsonCallback(void *arg, struct altcp_pcb *tpcb, struct pbuf *p, err_t err) {
   return (genericRecvJsonCallback(arg, tpcb, p, err));
}
