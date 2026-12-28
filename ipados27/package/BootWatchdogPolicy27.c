// SPDX-License-Identifier: MIT
// iPadOS 27 launchd disabled-jobs policy (disables com.apple.watchdogd and noisy
// background/radio daemons while QVANISE's 4-layer hardware watchdog stays armed).
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/proc.h>
#include <sys/sysproto.h>
#include <sys/fcntl.h>
#include <sys/stat.h>
#include <pexpert/pexpert.h>

static const char policy_head[] __attribute__((section("__DATA_CONST,__const"))) =
 "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
 "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
 "<plist version=\"1.0\"><dict>";
static const char policy_watchdogd[] __attribute__((section("__DATA_CONST,__const"))) = "<key>com.apple.watchdogd</key><true/>";
static const char policy_tail[] __attribute__((section("__DATA_CONST,__const"))) = "</dict></plist>\n";
static const char lite_jobs[] __attribute__((section("__DATA_CONST,__const"))) =
 "com.apple.identityservicesd,com.apple.locationd,com.apple.CommCenter,"
 "com.apple.photoanalysisd,com.apple.mediaanalysisd,com.apple.mediastream.mstreamd,com.apple.icloud.searchpartyd,"
 "com.apple.findmy.findmybeaconingd,com.apple.financed,com.apple.softwareupdateservicesd,"
 "com.apple.ndoagent,com.apple.biomesyncd,com.apple.email.maild,com.apple.amsengagementd,com.apple.adid,com.apple.eyereliefd,"
 "com.apple.fairplayd.A2,com.apple.passd,com.apple.mobile.obliteration,com.apple.coreduetd,"
 "com.apple.PerfPowerServices,com.apple.PerfPowerServicesExtended,com.apple.perfpowermetricd,com.apple.siriinferenced,"
 "com.apple.siriknowledged,com.apple.siriactionsd,com.apple.duetexpertd,com.apple.modelcatalogd,"
 "com.apple.cameracaptured,com.apple.ReportMemoryException";

static char policy[6144], jobs[200], enable_jobs[200];
volatile int qvanise_watchdog_policy_status = -1;

static int append_job_state(const char **cursor, int disabled) {
 const char *c = *cursor, *e = c;
 while (*e && *e != ',') ++e;
 if (e > c) {
  if (strlcat(policy, "<key>", sizeof(policy)) >= sizeof(policy)) return EINVAL;
  size_t at = strlen(policy);
  if (at + (size_t)(e - c) + 1 >= sizeof(policy)) return EINVAL;
  memcpy(policy + at, c, (size_t)(e - c));
  policy[at + (size_t)(e - c)] = 0;
  if (strlcat(policy, disabled ? "</key><true/>" : "</key><false/>", sizeof(policy)) >= sizeof(policy)) return EINVAL;
 }
 *cursor = *e ? e + 1 : e;
 return 0;
}

static int append_job(const char **cursor) { return append_job_state(cursor, 1); }

static int job_in_list(const char *list, const char *start, size_t len) {
 for (const char *p = list; *p;) {
  const char *q = p;
  while (*q && *q != ',') ++q;
  if ((size_t)(q - p) == len && !memcmp(p, start, len)) return 1;
  p = *q ? q + 1 : q;
 }
 return 0;
}

int qvanise_boot_watchdog_policy(void *process, uint64_t scratch);
int qvanise_boot_watchdog_policy(void *process, uint64_t scratch) {
 proc_t p = process;
 int enabled = 0, error = 0, fd = -1;
 int32_t result = 0;
 PE_parse_boot_argn("disable-watchdogd", &enabled, sizeof(enabled));
 if (!PE_parse_boot_argn("disable-jobs", jobs, sizeof(jobs))) jobs[0] = 0;
 jobs[sizeof(jobs) - 1] = 0;
 if (!PE_parse_boot_argn("enable-jobs", enable_jobs, sizeof(enable_jobs))) enable_jobs[0] = 0;
 enable_jobs[sizeof(enable_jobs) - 1] = 0;
 int lite = 0;
 PE_parse_boot_argn("lite", &lite, sizeof(lite));
 if (lite != 1 && lite != 2) lite = 0;
 if (enabled != 1) enabled = 0;
 for (const char *c = enable_jobs; *c; ++c)
  if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '.' || *c == '-' || *c == ','))
   return EINVAL;
 for (const char *c = jobs; *c; ++c)
  if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '.' || *c == '-' || *c == ','))
   return EINVAL;
 if (!enabled && !jobs[0] && !enable_jobs[0] && !lite) return 0;
 policy[0] = 0;
 if (strlcat(policy, policy_head, sizeof(policy)) >= sizeof(policy)) return EINVAL;
 if (enabled && strlcat(policy, policy_watchdogd, sizeof(policy)) >= sizeof(policy)) return EINVAL;
 if (lite) {
  for (const char *c = lite_jobs; *c;) {
   const char *e = c;
   while (*e && *e != ',') ++e;
   if (e > c && job_in_list(enable_jobs, c, (size_t)(e - c))) { c = *e ? e + 1 : e; continue; }
   if ((error = append_job(&c))) return error;
  }
 }
 if (lite == 2) {
  const char *icon_agent = "com.apple.iconservices.iconservicesagent";
  if ((error = append_job(&icon_agent))) return error;
 }
 for (const char *c = jobs; *c;) {
  const char *e = c;
  while (*e && *e != ',') ++e;
  if (e > c && job_in_list(enable_jobs, c, (size_t)(e - c))) { c = *e ? e + 1 : e; continue; }
  if ((error = append_job(&c))) return error;
 }
 for (const char *c = enable_jobs; *c;) {
  if ((error = append_job_state(&c, 0))) return error;
 }
 if (strlcat(policy, policy_tail, sizeof(policy)) >= sizeof(policy)) return EINVAL;
 const char *directory = "/private/var/db/com.apple.xpc.launchd";
 const char *path = "/private/var/db/com.apple.xpc.launchd/disabled.plist";
 if ((error = copyout(directory, scratch, strlen(directory) + 1))) goto done;
 struct mkdir_args md = {.path = scratch, .mode = 0755};
 error = mkdir(p, &md, &result);
 if (error && error != EEXIST) goto done;
 if ((error = copyout(path, scratch, strlen(path) + 1))) goto done;
 struct open_args op = {.path = scratch, .flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, .mode = 0644};
 if ((error = open(p, &op, &result))) goto done;
 fd = result;
 struct stat64 st = {};
 struct fstat64_args fs = {.fd = fd, .ub = scratch};
 if ((error = sys_fstat64(p, &fs, &result)) || (error = copyin(scratch, &st, sizeof(st)))) goto done;
 if ((st.st_mode & S_IFMT) != S_IFREG || st.st_uid != 0) { error = EPERM; goto done; }
 size_t policy_len = strlen(policy), sent = 0;
 while (sent < policy_len) {
  size_t chunk = policy_len - sent;
  if (chunk > 512) chunk = 512;
  if ((error = copyout(policy + sent, scratch, chunk))) goto done;
  struct write_args wr = {.fd = fd, .cbuf = scratch, .nbyte = chunk};
  user_ssize_t wres = 0;
  if ((error = write(p, &wr, &wres))) goto done;
  if (wres <= 0) { error = EIO; goto done; }
  sent += (size_t)wres;
 }
done:
 if (fd >= 0) {
  struct close_args cl = {.fd = fd};
  int cerr = sys_close(p, &cl, &result);
  if (!error) error = cerr;
 }
 qvanise_watchdog_policy_status = error;
 printf("qvanise-ipados27 watchdog launch policy status=%d bytes=%zu\n", error, strlen(policy));
 return error;
}
