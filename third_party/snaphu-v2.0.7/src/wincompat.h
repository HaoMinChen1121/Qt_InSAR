#include <io.h>
#include <direct.h>
#include <process.h>
#include <stdint.h>
#ifdef _MSC_VER
typedef int pid_t;
#endif
#define getpid _getpid
#define getcwd _getcwd
#define unlink _unlink
#define rmdir _rmdir
#define mkdir(path,mode) _mkdir(path)
#define gethostname(buf,len) (-1)
#define SIGHUP (-99)
#define RUSAGE_SELF 0
#define RUSAGE_CHILDREN 1
struct rusage {struct {long tv_sec,tv_usec;} ru_stime,ru_utime;};
static int getrusage(int id,struct rusage* r){return -1;}
