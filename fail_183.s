	.text
	.globl k
k:
	lhz r11, -4(r31)
	xori r9, r3, 10260
	lhz r31, 12(r7)
	or r31, r11, r6
	ori r8, r6, 64446
	cmpwi cr6, r9, 20599
	ble cr1, 1f
	addi r10, r31, 31032
	subf r6, r11, r8
1:
	xor r12, r30, r31
	blr
k_end:
f_callee:
	blr
