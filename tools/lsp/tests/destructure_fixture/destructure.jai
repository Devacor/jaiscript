var [ga, gb] = [1, "two"];
void f() {
	var [la, lb] = [1, 2];
	auto [ta, tb] = [3, 4];
	la = "one";
	print(la, lb, ta, tb);
}
f();
ga = 3.5;
print(ga, gb);
