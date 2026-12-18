	.text
	.globl k
k:
	rlwinm r8, r8, 29, 8, 21
	extsb. r11, r8
	extsb r30, r31
	rlwinm. r3, r5, 5, 29, 31
	add r12, r7, r8
	stw r12, 0(r9)
	slwi r30, r3, 31
	bl f_callee
	fcmpu cr2, f5, f4
	cmpwi cr2, r30, 1102
	stb r6, -8(r10)
	srwi r12, r9, 31
	add. r3, r6, r12
	cmpwi cr0, r7, 12323
	blt cr0, 1f
	bl f_callee
1:
	mcrxr cr0
	rlwinm. r30, r4, 19, 2, 27
	andi. r12, r7, 14402
	blr
k_end:
f_callee:
	blr
