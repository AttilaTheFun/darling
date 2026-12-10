#include <stddef.h>
#include <time.h>
#include "commpage.h"
#include <sys/mman.h>
#include <stdio.h>
#include <errno.h>
#include <tgmath.h>
#include <string.h>
#include <stdlib.h>
#if defined(__i386__) || defined(__x86_64__)
#include "cpu_caps_x86.h"
#endif
#include <unistd.h>
#include <sys/sysinfo.h>
#if defined(__aarch64__)
#include <sys/auxv.h>
#include <asm/hwcap.h>
#endif

// Include commpage definitions
#define PRIVATE
#if defined(__aarch64__)
#include <arm/cpu_capabilities.h>
#else
#include <i386/cpu_capabilities.h>
#endif

static const char* SIGNATURE32 = "commpage 32-bit";
static const char* SIGNATURE64 = "commpage 64-bit";

static uint64_t get_cpu_caps(void);

#define CGET(p) (commpage + ((p)-_COMM_PAGE_START_ADDRESS))

#include <sched.h>

// (juicebox) the processors this container may use: those the process may run on (boot.sh holds a boot to as many
// as its cgroup's share)

static unsigned int usable_cpus(void)
{
	static unsigned int cached;
	if (cached)
		return cached;
	unsigned long mask[16] = { 0 };
	unsigned int count = 0;
	// (one more than the highest processor's number: see above)
	if (sched_getaffinity(0, sizeof(mask), (void*) mask) == 0)
		for (unsigned int i = 0; i < 16; i++)
			if (mask[i])
				count = i * 8 * (unsigned int) sizeof(long) + 8 * (unsigned int) sizeof(long) - (unsigned int) __builtin_clzl(mask[i]);
	if (count == 0)
		count = (unsigned int) sysconf(_SC_NPROCESSORS_ONLN);
	if (count == 0)
		count = 1;
	if (count > 255)
		count = 255;
	cached = count;
	return count;
}

void commpage_setup(bool _64bit)
{
	uint8_t* commpage;
	uint64_t* cpu_caps64;
	uint32_t* cpu_caps;
	uint16_t* version;
	char* signature;
	uint64_t my_caps;
	uint8_t *ncpus, *nactivecpus;
	uint8_t *physcpus, *logcpus;
	uint8_t *user_page_shift, *kernel_page_shift;
	struct sysinfo si;
	void* base = (void*)(_64bit ? _COMM_PAGE64_BASE_ADDRESS : _COMM_PAGE32_BASE_ADDRESS);
	size_t length = _64bit ? _COMM_PAGE64_AREA_LENGTH : _COMM_PAGE32_AREA_LENGTH;

	commpage = (uint8_t*) mmap(base, length, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE, -1, 0);
	// Kernels before 4.17 ignore MAP_FIXED_NOREPLACE and treat the address as a hint.
	if (commpage != MAP_FAILED && commpage != base)
	{
		munmap(commpage, length);
		commpage = MAP_FAILED;
		errno = EEXIST;
	}
	if (commpage == MAP_FAILED)
	{
		fprintf(stderr, "Cannot mmap commpage: %s\n", strerror(errno));
		exit(1);
	}

	signature = (char*)CGET(_COMM_PAGE_SIGNATURE);
	version = (uint16_t*)CGET(_COMM_PAGE_VERSION);
	cpu_caps64 = (uint64_t*)CGET(_COMM_PAGE_CPU_CAPABILITIES64);
   	cpu_caps = (uint32_t*)CGET(_COMM_PAGE_CPU_CAPABILITIES);

	strcpy(signature, _64bit ? SIGNATURE64 : SIGNATURE32);
	*version = _COMM_PAGE_THIS_VERSION;

	ncpus = (uint8_t*)CGET(_COMM_PAGE_NCPUS);
	*ncpus = usable_cpus();

	nactivecpus = (uint8_t*)CGET(_COMM_PAGE_ACTIVE_CPUS);
	*nactivecpus = usable_cpus();

	// Better imprecise information than no information
	physcpus = (uint8_t*)CGET(_COMM_PAGE_PHYSICAL_CPUS);
	logcpus = (uint8_t*)CGET(_COMM_PAGE_LOGICAL_CPUS);
	*physcpus = *logcpus = *ncpus;

	// I'm not sure if Linux has separate page sizes for kernel and user space.
	// Apple's code uses left shift logical (1 << user_page_shift) to get the page size value.
	// Since it's very unlikely that the page size won't be a power of 2, we can use __builtin_ctzl()
	// as a substitute for log2().
	user_page_shift = (uint8_t*)CGET(_64bit ? _COMM_PAGE_USER_PAGE_SHIFT_64 : _COMM_PAGE_USER_PAGE_SHIFT_32);
	kernel_page_shift = (uint8_t*)CGET(_COMM_PAGE_KERNEL_PAGE_SHIFT);
	*kernel_page_shift = *user_page_shift = (uint8_t)__builtin_ctzl(sysconf(_SC_PAGESIZE));

	my_caps = get_cpu_caps();
	// x86Sim: the cache line size bits (kCache32/64/128) were never set. vImage (vImageBuffer_Init, also its copy in
	// libCGInterfaces) aligns rowBytes to twice the cache line size read from here: with 0 every rowBytes came out 0,
	// vImageCreateCGImageFromBuffer then mmap()ed 0 bytes and failed, and MercuryPosterExtension (the default
	// wallpaper) crashed creating its snapshot (Swift trap in vImage_Buffer.createCGImage). x86-64 lines are 64 bytes.
	my_caps |= kCache64;
	if (*ncpus == 1)
		my_caps |= kUP;

	*cpu_caps = (uint32_t) my_caps;
	*cpu_caps64 = my_caps;

	if (sysinfo(&si) == 0)
	{
		uint64_t* memsize = (uint64_t*)CGET(_COMM_PAGE_MEMORY_SIZE);
		*memsize = si.totalram * si.mem_unit;
	}

#if defined(__aarch64__)
	if (_64bit)
	{
		// the user timebase: mach_absolute_time is the counter plus this offset, with no call
		uint64_t frequency;
		__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
		if (frequency == 24000000)
		{
			uint64_t narrowest = ~0ull, offset = 0;
			for (int i = 0; i < 4; i++)
			{
				struct timespec now;
				uint64_t before, after;
				__asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(before));
				clock_gettime(CLOCK_MONOTONIC, &now);
				__asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(after));
				if (after - before < narrowest)
				{
					narrowest = after - before;
					uint64_t ns = (uint64_t) now.tv_sec * 1000000000ull + (uint64_t) now.tv_nsec;
					offset = (uint64_t) ((unsigned __int128) ns * 3 / 125) - (before + (after - before) / 2);
				}
			}
			*(uint64_t*)CGET(_COMM_PAGE_START_ADDRESS + 0x088) = offset; // _COMM_PAGE_TIMEBASE_OFFSET
			*(uint8_t*)CGET(_COMM_PAGE_START_ADDRESS + 0x090) = 1;       // _COMM_PAGE_USER_TIMEBASE: USER_TIMEBASE_SPEC
		}
		{
			extern const ptrdiff_t __rseq_offset;
			extern const unsigned int __rseq_size;
			if (__rseq_size >= 20)
			{
				*(int64_t*)CGET(_COMM_PAGE_START_ADDRESS + 0xFE0) = __rseq_offset;
				*(uint64_t*)CGET(_COMM_PAGE_START_ADDRESS + 0xFE8) = 0x7273657120757063ull; // "cpu qesr"
			}
		}
		// the read-only commpage: the same fields at the same offsets (the page shifts above all), at 0xFFFFF4000
		*(uint16_t*)CGET(_COMM_PAGE_START_ADDRESS + 0x026) = 64; // cache line size
		*(uint8_t*)CGET(_COMM_PAGE_START_ADDRESS + 0x02F) = 1;   // CPU clusters
		void* ro = mmap((void*)0xFFFFF4000UL, 0x4000, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE, -1, 0);
		if (ro == (void*)0xFFFFF4000UL)
		{
			memcpy(ro, commpage, length < 0x4000 ? length : 0x4000);
			mprotect(ro, 0x4000, PROT_READ);
		}
		else
			fprintf(stderr, "Cannot mmap the read-only commpage: %s\n", strerror(errno));
	}
#endif
	// The commpage is only written here; guest code only reads it. Darling
	// puts no routines in the text part of the area, so none of it is
	// executable.
	if (mprotect(commpage, length, PROT_READ) != 0)
	{
		fprintf(stderr, "Cannot protect commpage: %s\n", strerror(errno));
		exit(1);
	}
}

uint64_t get_cpu_caps(void)
{
	uint64_t caps = 0;

#if defined(__aarch64__)
	unsigned long hwcap = getauxval(AT_HWCAP);

	// NEON/Advanced SIMD is always present on ARM64
	caps |= kHasNeon;
	caps |= kHasVfp;
	caps |= kHasFMA;

	if (hwcap & HWCAP_FP)
		caps |= kHasVfp;
	if (hwcap & HWCAP_FPHP)
		caps |= kHasNeonFP16;
	if (hwcap & HWCAP_ASIMDHP)
		caps |= kHasNeonHPFP;
	if (hwcap & HWCAP_ATOMICS)
		caps |= kHasARMv81Atomics;
	if (hwcap & HWCAP_CRC32)
		caps |= kHasARMv8Crc32;
	if (hwcap & HWCAP_AES)
		caps |= kHasARMv8Crypto;
	if (hwcap & HWCAP_SHA2)
		caps |= kHasARMv8Crypto;
#ifdef HWCAP_SHA512
	if (hwcap & HWCAP_SHA512)
		caps |= kHasARMv82SHA512;
#endif
#ifdef HWCAP_SHA3
	if (hwcap & HWCAP_SHA3)
		caps |= kHasARMv82SHA3;
#endif
	if (hwcap & HWCAP_EVTSTRM)
		caps |= kHasEvent;

#else /* x86 */
	{
		struct x86_cpu_features features;

		x86_cpu_features_read(&features);
		caps = x86_cpu_caps_decode(&features);
	}
#endif /* __aarch64__ */

	return caps;
}

unsigned long commpage_address(bool _64bit)
{
	return _64bit ? _COMM_PAGE64_BASE_ADDRESS : _COMM_PAGE32_BASE_ADDRESS;
}

unsigned long commpage_length(bool _64bit)
{
	return _64bit ? _COMM_PAGE64_AREA_LENGTH : _COMM_PAGE32_AREA_LENGTH;
}

