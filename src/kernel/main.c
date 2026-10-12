#include "arch/mod.h"
#include "lib/mod.h"
#include "mem/mod.h"

volatile static int started = 0;

// cpu-0完成串行测试后置1, 两个CPU再一起做并发测试
volatile static int serial_done = 0;

/*--------------------------------- 测试代码 ----------------------------------*/

// 测试目标: 耗尽内核/用户区域内存, 验证内存耗尽时的panic是否正常触发
// 作为负向测试NEGATIVE_TEST=13/14运行
void test_case_1()
{
    while (1)
        pmem_alloc(true);
}

#define TEST_CNT 10

// 测试目标: 常规申请和释放操作
void test_case_2()
{
    alloc_region_t *user_ar = &user_region;
    uint64 user_pages[TEST_CNT];

    for (int i = 0; i < TEST_CNT; i++)
        user_pages[i] = 0;

    printf("=== test_case_2: Phase 1 - Allocate User Pages ===\n");
    for (int i = 0; i < TEST_CNT; i++)
    {
        user_pages[i] = (uint64)pmem_alloc(false);

        printf("Allocated user page[%d] @ %p\n", i, (void *)user_pages[i]);

        if (!(user_pages[i] >= user_ar->begin && user_pages[i] < user_ar->end))
        {
            printf("Assertion failed: Page address out of bounds! Page: %p, Region: [%p, %p)\n",
                   (void *)user_pages[i], (void *)user_ar->begin, (void *)user_ar->end);
            panic("Page address out of user region bounds");
        }

        memset((void *)user_pages[i], 0xAA, PGSIZE);
    }

    printf("=== test_case_2: Phase 2 - Pre-free Check ===\n");
    spinlock_acquire(&user_ar->lk);
    int expected_before = (user_ar->end - user_ar->begin) / PGSIZE - TEST_CNT;
    int actual = user_ar->allocable;
    printf("Expected allocable: %d, Actual: %d\n", expected_before, actual);
    assert(actual == expected_before, "Allocable count incorrect before free");
    spinlock_release(&user_ar->lk);

    printf("=== test_case_2: Phase 3 - Free Pages ===\n");
    for (int i = 0; i < TEST_CNT; i++)
    {
        pmem_free(user_pages[i], false);
        printf("Free user page[%d] @ %p\n", i, (void *)user_pages[i]);
    }

    printf("=== test_case_2: Phase 4 - Post-free Check ===\n");
    spinlock_acquire(&user_ar->lk);
    int expected_after = (user_ar->end - user_ar->begin) / PGSIZE;
    actual = user_ar->allocable;
    printf("Expected allocable: %d, Actual: %d\n", expected_after, actual);
    assert(actual == expected_after, "Allocable count not restored after free");
    if (user_ar->list_head.next != NULL)
        printf("Free list head @ %p\n", user_ar->list_head.next);
    else
        panic("Free list is empty after freeing pages");
    spinlock_release(&user_ar->lk);

    printf("=== test_case_2: Phase 5 - Reallocate & Verify Zero ===\n");
    for (int i = 0; i < TEST_CNT; i++)
    {
        void *page = pmem_alloc(false);
        printf("Reallocated page[%d] @ %p\n", i, page);

        bool non_zero = false;
        for (int j = 0; j < PGSIZE / sizeof(int); j++)
        {
            if (((int *)page)[j] != 0)
            {
                non_zero = true;
                printf("Non-zero value detected at offset %d: 0x%x\n", j, ((int *)page)[j]);
                break;
            }
        }
        assert(!non_zero, "Memory not zeroed after free");
        printf("Zero verification passed\n");
    }

    printf("test_case_2 passed!\n");
}

// 测试目标: 映射和解映射是否正确执行
void test_mapping_and_unmapping()
{
    // 1. 初始化测试页表
    pte_t *pte;
    pgtbl_t pgtbl = (pgtbl_t)pmem_alloc(true);
    memset(pgtbl, 0, PGSIZE);

    // 2. 准备测试条件
    uint64 va_1 = 0x100000;
    uint64 va_2 = 0x8000;
    uint64 pa_1 = (uint64)pmem_alloc(false);
    uint64 pa_2 = (uint64)pmem_alloc(false);

    // 3. 建立映射
    vm_mappages(pgtbl, va_1, pa_1, PGSIZE, PTE_R | PTE_W);
    vm_mappages(pgtbl, va_2, pa_2, PGSIZE, PTE_R);

    // 4. 验证映射结果
    pte = vm_getpte(pgtbl, va_1, false);
    assert(pte != NULL, "test_mapping_and_unmapping: pte_1 not found");
    assert((*pte & PTE_V) != 0, "test_mapping_and_unmapping: pte_1 not valid");
    assert(PTE_TO_PA(*pte) == pa_1, "test_mapping_and_unmapping: pa_1 mismatch");
    assert((*pte & (PTE_R | PTE_W)) == (PTE_R | PTE_W), "test_mapping_and_unmapping: flag_1 mismatch");

    pte = vm_getpte(pgtbl, va_2, false);
    assert(pte != NULL, "test_mapping_and_unmapping: pte_2 not found");
    assert((*pte & PTE_V) != 0, "test_mapping_and_unmapping: pte_2 not valid");
    assert(PTE_TO_PA(*pte) == pa_2, "test_mapping_and_unmapping: pa_2 mismatch");
    assert((*pte & PTE_R) == PTE_R, "test_mapping_and_unmapping: flag_2 mismatch");

    // 5. 解除映射
    vm_unmappages(pgtbl, va_1, PGSIZE, true);
    vm_unmappages(pgtbl, va_2, PGSIZE, true);

    // 6. 验证解除映射结果
    pte = vm_getpte(pgtbl, va_1, false);
    assert(pte != NULL, "test_mapping_and_unmapping: pte_1 not found");
    assert((*pte & PTE_V) == 0, "test_mapping_and_unmapping: pte_1 still valid");
    pte = vm_getpte(pgtbl, va_2, false);
    assert(pte != NULL, "test_mapping_and_unmapping: pte_2 not found");
    assert((*pte & PTE_V) == 0, "test_mapping_and_unmapping: pte_2 still valid");

    // 7. 由于页表的释放函数还没实现, 作为测试用例可以展示不释放页表空间

    printf("test_mapping_and_unmapping passed!\n");
}

/*------------------------- 补充的物理内存测试用例 -------------------------*/

// 双核同步屏障: 两个CPU都到达后一起继续
volatile static int conc_count = 0;

static void conc_barrier(void)
{
    __sync_fetch_and_add(&conc_count, 1);
    int target = ((conc_count + 1) / 2) * 2;
    while (conc_count < target)
        ;
}

// 双核并发压力测试: 每个CPU申请n个页并写入带CPU编号的标记,
// 等对方也完成后互相验证内容(若发生重复分配会被立即发现), 最后全部释放
static void conc_stress(int id, bool in_kernel, int n, uint64 *pages)
{
    for (int i = 0; i < n; i++)
    {
        uint32 *w = (uint32 *)pmem_alloc(in_kernel);
        pages[i] = (uint64)w;
        w[0] = 0xC0FFEE00u | (uint32)id;
        w[1] = (uint32)i;
        for (int j = 2; j < PGSIZE / (int)sizeof(uint32); j++)
            w[j] = 0x5A5A0000u + ((uint32)id << 20) + (uint32)i + (uint32)j;
    }

    conc_barrier();

    for (int i = 0; i < n; i++)
    {
        uint32 *w = (uint32 *)pages[i];
        assert(w[0] == (0xC0FFEE00u | (uint32)id), "conc: page reused by other cpu");
        assert(w[1] == (uint32)i, "conc: page index mismatch");
        for (int j = 2; j < PGSIZE / (int)sizeof(uint32); j++)
            assert(w[j] == 0x5A5A0000u + ((uint32)id << 20) + (uint32)i + (uint32)j, "conc: data corrupted");
    }

    conc_barrier();

    for (int i = 0; i < n; i++)
        pmem_free(pages[i], in_kernel);

    conc_barrier();
}

void test_pmem_concurrent(int id)
{
    // 用户区各1024页, 内核区各400页(留出页表占用的余量)
    static uint64 user_pages[2][1024];
    static uint64 kern_pages[2][400];

    if (id == 0)
        printf("=== test_pmem_concurrent ===\n");

    // 先对齐两核, 记录基准值, 第二道屏障后才允许开始申请,
    // 否则某个CPU可能抢在基准值读取之前就开始分配
    conc_barrier();
    uint32 user_before = user_region.allocable;
    uint32 kern_before = kern_region.allocable;
    conc_barrier();

    conc_stress(id, false, 1024, user_pages[id]);
    conc_stress(id, true, 400, kern_pages[id]);

    if (id == 0)
    {
        // 申请和释放必须完全抵消, 不能泄漏页
        assert(user_region.allocable == user_before, "conc: user pages leaked");
        assert(kern_region.allocable == kern_before, "conc: kernel pages leaked");
        printf("test_pmem_concurrent passed!\n");
    }
}

// 测试目标: 物理内存布局、两个区域的分离、页面读写与清零
void test_pmem_regions()
{
    printf("=== test_pmem_regions ===\n");

    assert(kern_region.begin == (uint64)ALLOC_BEGIN, "regions: kern begin mismatch");
    assert(kern_region.end == kern_region.begin + (uint64)KERN_PAGES * PGSIZE, "regions: kern end mismatch");
    assert(user_region.begin == kern_region.end, "regions: regions not adjacent");
    assert(user_region.end == (uint64)ALLOC_END, "regions: user end mismatch");

    uint32 *kp = (uint32 *)pmem_alloc(true);
    uint32 *up = (uint32 *)pmem_alloc(false);
    assert((uint64)kp >= kern_region.begin && (uint64)kp < kern_region.end, "regions: kern alloc out of bounds");
    assert((uint64)up >= user_region.begin && (uint64)up < user_region.end, "regions: user alloc out of bounds");

    // 整页写入/读回, 验证两块互不影响
    for (int i = 0; i < PGSIZE / (int)sizeof(uint32); i++)
    {
        kp[i] = 0x11110000u + (uint32)i;
        up[i] = 0x22220000u + (uint32)i;
    }
    for (int i = 0; i < PGSIZE / (int)sizeof(uint32); i++)
    {
        assert(kp[i] == 0x11110000u + (uint32)i, "regions: kern page integrity");
        assert(up[i] == 0x22220000u + (uint32)i, "regions: user page integrity");
    }

    // 释放后立即申请应得到同一页, 且内容被清零
    pmem_free((uint64)kp, true);
    uint32 *kp2 = (uint32 *)pmem_alloc(true);
    assert(kp2 == kp, "regions: LIFO broken");
    for (int i = 0; i < PGSIZE / (int)sizeof(uint32); i++)
        assert(kp2[i] == 0, "regions: page not zeroed");

    pmem_free((uint64)kp2, true);
    pmem_free((uint64)up, false);

    printf("test_pmem_regions passed!\n");
}

// 测试目标: 空闲链表的后进先出顺序
void test_pmem_order()
{
    printf("=== test_pmem_order ===\n");

    uint64 a = (uint64)pmem_alloc(false);
    uint64 b = (uint64)pmem_alloc(false);
    uint64 c = (uint64)pmem_alloc(false);
    assert(a != b && b != c && a != c, "order: duplicate page");

    // 后释放的页先被分配
    pmem_free(b, false);
    pmem_free(c, false);
    assert((uint64)pmem_alloc(false) == c, "order: not LIFO (c)");
    assert((uint64)pmem_alloc(false) == b, "order: not LIFO (b)");

    pmem_free(b, false);
    pmem_free(c, false);
    pmem_free(a, false);

    printf("test_pmem_order passed!\n");
}

/*------------------------- 补充的虚拟内存测试用例 -------------------------*/

// 测试目标: vm_getpte的返回语义与页表复用
void test_vm_getpte()
{
    printf("=== test_vm_getpte ===\n");

    pgtbl_t tbl = (pgtbl_t)pmem_alloc(true);
    memset(tbl, 0, PGSIZE);

    // 1. 无映射且alloc=false: 中间页表不存在, 返回NULL
    assert(vm_getpte(tbl, PGSIZE, false) == NULL, "getpte: should return NULL");

    // 2. 建立映射后, alloc=false/true应返回同一个PTE指针
    uint64 pa = (uint64)pmem_alloc(false);
    vm_mappages(tbl, PGSIZE * 3, pa, PGSIZE, PTE_R);
    pte_t *p1 = vm_getpte(tbl, PGSIZE * 3, false);
    pte_t *p2 = vm_getpte(tbl, PGSIZE * 3, true);
    assert(p1 != NULL && p1 == p2, "getpte: pointer unstable");

    // 3. 同一2MB区域内的映射复用中间页表(不申请新的内核页)
    uint32 alloc_before = kern_region.allocable;
    uint64 pa2 = (uint64)pmem_alloc(false);
    vm_mappages(tbl, PGSIZE * 7, pa2, PGSIZE, PTE_R);
    assert(kern_region.allocable == alloc_before, "getpte: page tables not reused");

    // 4. 跨2MB边界需要新的低级页表(恰好申请一个内核页)
    uint64 pa3 = (uint64)pmem_alloc(false);
    vm_mappages(tbl, PGSIZE * 512, pa3, PGSIZE, PTE_R);
    assert(kern_region.allocable + 1 == alloc_before, "getpte: new level-0 table expected");

    vm_unmappages(tbl, PGSIZE * 3, PGSIZE, true);
    vm_unmappages(tbl, PGSIZE * 7, PGSIZE, true);
    vm_unmappages(tbl, PGSIZE * 512, PGSIZE, true);

    printf("test_vm_getpte passed!\n");
}

// 测试目标: 多页映射、部分解映射、覆盖映射等边界情况
void test_vm_boundaries()
{
    printf("=== test_vm_boundaries ===\n");

    pgtbl_t tbl = (pgtbl_t)pmem_alloc(true);
    memset(tbl, 0, PGSIZE);

    // 从用户区申请页, 找到4个连续物理页用于多页映射
    // (并发测试的申请/释放打乱了链表前部的顺序, 但后面的空闲页仍连续升序, 扩展搜索即可找到)
#define POOL_MAX 3072
    static uint64 pool[POOL_MAX];
    int cnt = 0;
    int start = -1;
    int64 dir = 0;

    while (start < 0 && cnt < POOL_MAX)
    {
        pool[cnt++] = (uint64)pmem_alloc(false);
        if (cnt >= 4)
        {
            int i = cnt - 4;
            int64 d = (int64)pool[i + 1] - (int64)pool[i];
            if ((d == PGSIZE || d == -(int64)PGSIZE) &&
                (int64)pool[i + 2] == (int64)pool[i] + 2 * d &&
                (int64)pool[i + 3] == (int64)pool[i] + 3 * d)
            {
                start = i;
                dir = d;
            }
        }
    }
    assert(start >= 0, "boundaries: no contiguous pages found");

    uint64 base = (dir > 0) ? pool[start] : pool[start + 3];
    for (int i = 0; i < cnt; i++)
        if (i < start || i > start + 3)
            pmem_free(pool[i], false);

    // 1. 多页映射: len = 3 * PGSIZE + 123, 覆盖4页
    uint64 va = PGSIZE * 5;
    uint64 len = 3 * PGSIZE + 123;
    vm_mappages(tbl, va, base, len, PTE_R | PTE_W);

    for (int i = 0; i < 4; i++)
    {
        pte_t *pte = vm_getpte(tbl, va + i * PGSIZE, false);
        assert(pte != NULL && (*pte & PTE_V), "boundaries: pte not valid");
        assert(PTE_TO_PA(*pte) == base + i * PGSIZE, "boundaries: pa mismatch");
        assert(PTE_FLAGS(*pte) == (PTE_V | PTE_R | PTE_W), "boundaries: flags mismatch");
    }

    // 长度不足一页的部分不应覆盖第五页
    pte_t *pte = vm_getpte(tbl, va + 4 * PGSIZE, false);
    assert(pte != NULL && (*pte & PTE_V) == 0, "boundaries: mapped too many pages");

    // 2. 部分解映射: 释放中间两页
    vm_unmappages(tbl, va + PGSIZE, 2 * PGSIZE, true);
    pte = vm_getpte(tbl, va, false);
    assert(*pte & PTE_V, "boundaries: page0 wrongly unmapped");
    pte = vm_getpte(tbl, va + PGSIZE, false);
    assert((*pte & PTE_V) == 0, "boundaries: page1 still valid");
    pte = vm_getpte(tbl, va + 2 * PGSIZE, false);
    assert((*pte & PTE_V) == 0, "boundaries: page2 still valid");
    pte = vm_getpte(tbl, va + 3 * PGSIZE, false);
    assert(*pte & PTE_V, "boundaries: page3 wrongly unmapped");

    // 3. 覆盖映射: 同一VA重新映射到新物理页和新权限
    uint64 pa_new = (uint64)pmem_alloc(false);
    vm_mappages(tbl, va + PGSIZE, pa_new, PGSIZE, PTE_R | PTE_X);
    pte = vm_getpte(tbl, va + PGSIZE, false);
    assert(PTE_TO_PA(*pte) == pa_new, "boundaries: remap pa mismatch");
    assert(PTE_FLAGS(*pte) == (PTE_V | PTE_R | PTE_X), "boundaries: remap flags mismatch");

    // 清理
    vm_unmappages(tbl, va, PGSIZE, true);
    vm_unmappages(tbl, va + PGSIZE, PGSIZE, true);
    vm_unmappages(tbl, va + 3 * PGSIZE, PGSIZE, true);

    printf("test_vm_boundaries passed!\n");
}

/*--------------------------- 负向测试(panic路径) ---------------------------*/

// 需要验证panic路径时, 将NEGATIVE_TEST置为对应编号并重新编译运行:
// 1: pmem_free 页未对齐            2: pmem_free 页不属于目标区域
// 3: vm_mappages va未对齐          4: vm_mappages pa未对齐
// 5: vm_mappages len为0            6: vm_mappages 映射范围超过VA_MAX
// 7: vm_mappages pgtbl为空
// 8: vm_unmappages 解除未映射的页  9: vm_unmappages va未对齐
// 10: vm_unmappages 范围超过VA_MAX 11: vm_getpte va超过VA_MAX
// 12: vm_getpte 中间PTE是叶子
// 13: pmem_alloc 耗尽内核区        14: pmem_alloc 耗尽用户区
// 15: vm_unmappages 页表存在但页未映射
#define NEGATIVE_TEST 0

void negative_test(int which)
{
    pgtbl_t tbl;
    uint64 page;

    switch (which)
    {
    case 1:
        pmem_free((uint64)pmem_alloc(false) + 1, false);
        break;
    case 2:
        pmem_free((uint64)ALLOC_BEGIN, false);
        break;
    case 3:
        tbl = (pgtbl_t)pmem_alloc(true);
        memset(tbl, 0, PGSIZE);
        vm_mappages(tbl, 1, (uint64)pmem_alloc(false), PGSIZE, PTE_R);
        break;
    case 4:
        tbl = (pgtbl_t)pmem_alloc(true);
        memset(tbl, 0, PGSIZE);
        vm_mappages(tbl, 0, 1, PGSIZE, PTE_R);
        break;
    case 5:
        tbl = (pgtbl_t)pmem_alloc(true);
        memset(tbl, 0, PGSIZE);
        vm_mappages(tbl, 0, (uint64)pmem_alloc(false), 0, PTE_R);
        break;
    case 6:
        tbl = (pgtbl_t)pmem_alloc(true);
        memset(tbl, 0, PGSIZE);
        vm_mappages(tbl, VA_MAX - PGSIZE, (uint64)pmem_alloc(false), 2 * PGSIZE, PTE_R);
        break;
    case 7:
        vm_mappages(NULL, 0, (uint64)pmem_alloc(false), PGSIZE, PTE_R);
        break;
    case 8:
        tbl = (pgtbl_t)pmem_alloc(true);
        memset(tbl, 0, PGSIZE);
        vm_unmappages(tbl, PGSIZE, PGSIZE, true);
        break;
    case 9:
        tbl = (pgtbl_t)pmem_alloc(true);
        memset(tbl, 0, PGSIZE);
        vm_unmappages(tbl, 1, PGSIZE, true);
        break;
    case 10:
        tbl = (pgtbl_t)pmem_alloc(true);
        memset(tbl, 0, PGSIZE);
        vm_unmappages(tbl, VA_MAX - PGSIZE, 2 * PGSIZE, true);
        break;
    case 11:
        tbl = (pgtbl_t)pmem_alloc(true);
        memset(tbl, 0, PGSIZE);
        vm_getpte(tbl, VA_MAX, false);
        break;
    case 12:
        tbl = (pgtbl_t)pmem_alloc(true);
        memset(tbl, 0, PGSIZE);
        page = (uint64)pmem_alloc(false);
        tbl[0] = PA_TO_PTE(page) | PTE_V | PTE_R; // 伪造一个叶子中间项
        vm_getpte(tbl, PGSIZE, false);
        break;
    case 13:
        test_case_1(); // 耗尽内核区
        break;
    case 14:
        while (1)
            pmem_alloc(false); // 耗尽用户区
        break;
    case 15:
        tbl = (pgtbl_t)pmem_alloc(true);
        memset(tbl, 0, PGSIZE);
        vm_mappages(tbl, PGSIZE * 3, (uint64)pmem_alloc(false), PGSIZE, PTE_R);
        vm_unmappages(tbl, PGSIZE * 4, PGSIZE, true); // 页表已存在但该页未映射
        break;
    }
}

int main()
{
    int cpuid = r_tp();

    if (cpuid == 0)
    {
        print_init();
        pmem_init();
        kvm_init();
        kvm_inithart();

        printf("cpu %d is booting!\n", cpuid);
        __sync_synchronize();
        started = 1;
    }
    else
    {
        // 等待cpu-0完成内核页表的初始化
        while (started == 0)
            ;
        __sync_synchronize();

        kvm_inithart();
        printf("cpu %d is booting!\n", cpuid);
    }

    if (cpuid != 0)
    {
        // cpu-1等待cpu-0完成串行测试, 然后两个CPU一起做并发压力测试
        while (serial_done == 0)
            ;
        __sync_synchronize();
        test_pmem_concurrent(cpuid);
        while (1)
            ;
    }

#if NEGATIVE_TEST != 0
    printf("=== negative test %d (expect panic) ===\n", NEGATIVE_TEST);
    negative_test(NEGATIVE_TEST);
    printf("negative test %d: expected panic did not happen!\n", NEGATIVE_TEST);
    panic("negative_test: expected panic was not triggered");
    while (1)
        ;
#else
    /*------------------- README第一阶段 test-2: 物理页管理 -------------------*/

    test_case_2();

    /*------------------- README第二阶段 test-1: 页表映射 -------------------*/

    pgtbl_t test_pgtbl = pmem_alloc(true);
    uint64 mem[5];
    for (int i = 0; i < 5; i++)
        mem[i] = (uint64)pmem_alloc(false);

    printf("\ntest-1\n\n");
    vm_mappages(test_pgtbl, 0, mem[0], PGSIZE, PTE_R);
    vm_mappages(test_pgtbl, PGSIZE * 10, mem[1], PGSIZE / 2, PTE_R | PTE_W);
    vm_mappages(test_pgtbl, PGSIZE * 512, mem[2], PGSIZE - 1, PTE_R | PTE_X);
    vm_mappages(test_pgtbl, PGSIZE * 512 * 512, mem[2], PGSIZE, PTE_R | PTE_X);
    vm_mappages(test_pgtbl, VA_MAX - PGSIZE, mem[4], PGSIZE, PTE_W);
    vm_print(test_pgtbl);

    printf("\ntest-2\n\n");
    vm_mappages(test_pgtbl, 0, mem[0], PGSIZE, PTE_W);
    vm_unmappages(test_pgtbl, PGSIZE * 10, PGSIZE, true);
    vm_unmappages(test_pgtbl, PGSIZE * 512, PGSIZE, true);
    vm_print(test_pgtbl);

    /*---------------------- README第二阶段 test-2: 映射与解映射 ----------------------*/

    test_mapping_and_unmapping();

    /*--------------------------- 补充测试 ---------------------------*/

    test_vm_getpte();
    test_vm_boundaries();
    test_pmem_regions();
    test_pmem_order();

    /*---------------------- 双核并发压力测试(两个CPU) ----------------------*/

    __sync_synchronize();
    serial_done = 1;

    test_pmem_concurrent(cpuid);

    printf("all tests passed!\n");

    while (1)
        ;
#endif
}
