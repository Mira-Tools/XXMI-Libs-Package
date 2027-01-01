// The remembered casts against dynamic_cast, for every pair of classes of a small family.
#include <iostream>
#include <iterator>
#include <vector>
#include "../../DirectX11/Mira/KnownCast.h"

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		std::cout << "FAIL " << what << "\n";
		failures++;
	}
}

// As the parts of an expression are made, with several bases, some without virtual functions:
struct Token { virtual ~Token() = default; int position = 1; };
struct Operand { int plain = 2; };
struct Evaluatable { virtual ~Evaluatable() = default; virtual int evaluate() { return 3; } };
struct Finalisable { virtual void finalise() {} };
struct Walkable { virtual void walk() {} };
struct Tree : Token, Operand, Finalisable, Walkable { int tokens[4] = {}; };
struct OperatorToken : Token {};
struct Operator : OperatorToken, Evaluatable, Finalisable, Walkable { void walk() override {} };
struct Plus : Operator { int evaluate() override { return 5; } };
struct Value : Token, Operand, Evaluatable {};
struct Shared : virtual Token { int more = 6; };
struct Diamond : Shared, virtual Evaluatable {};
template <int N> struct Many : Evaluatable { int evaluate() override { return N; } };

template <class To, class From> static void pair(From *from)
{
	for (int i = 0; i < 3; i++)
		check(known_cast<To*>(from) == dynamic_cast<To*>(from), "a cast leads where dynamic_cast does");
	check(known_cast<const To*>(static_cast<const From*>(from)) == dynamic_cast<const To*>(static_cast<const From*>(from)), "and so does one of a constant");
}
template <class From> static void all(From *from)
{
	pair<Token>(from); pair<Operand>(from); pair<Evaluatable>(from); pair<Finalisable>(from); pair<Walkable>(from); pair<Tree>(from);
	pair<OperatorToken>(from); pair<Operator>(from); pair<Plus>(from); pair<Value>(from); pair<Shared>(from); pair<Diamond>(from);
}
template <class Object> static void object()
{
	Object o;
	if constexpr (std::is_convertible_v<Object*, Token*>) all<Token>(&o);
	if constexpr (std::is_convertible_v<Object*, Evaluatable*>) all<Evaluatable>(&o);
	if constexpr (std::is_convertible_v<Object*, Finalisable*>) all<Finalisable>(&o);
	if constexpr (std::is_convertible_v<Object*, Walkable*>) all<Walkable>(&o);
}
template <int... N> static void many(std::integer_sequence<int, N...>)
{
	std::vector<std::unique_ptr<Evaluatable>> objects;
	(objects.push_back(std::make_unique<Many<N>>()), ...);
	for (int round = 0; round < 3; round++) {
		for (size_t i = 0; i < objects.size(); i++) {
			check(known_cast<Many<7>*>(objects[i].get()) == dynamic_cast<Many<7>*>(objects[i].get()), "more classes than are remembered");
			check(known_cast<Many<70>*>(objects[i].get()) == dynamic_cast<Many<70>*>(objects[i].get()), "more classes than are remembered");
		}
	}
}

int main()
{
	for (int round = 0; round < 2; round++) {
		object<Token>(); object<Tree>(); object<OperatorToken>(); object<Operator>(); object<Plus>(); object<Value>(); object<Shared>(); object<Diamond>();
	}
	many(std::make_integer_sequence<int, 100>());

	check(!known_cast<Value*>(static_cast<Token*>(nullptr)), "nothing stays nothing");
	std::shared_ptr<Token> plus = std::make_shared<Plus>();
	auto evaluatable = known_pointer_cast<Evaluatable>(plus);
	check(evaluatable == std::dynamic_pointer_cast<Evaluatable>(plus), "a shared one leads there, too");
	check(evaluatable->evaluate() == 5 && plus.use_count() == 2, "and shares");
	check(!known_pointer_cast<Value>(plus) && plus.use_count() == 2, "or not");

	if (failures)
		return 1;
	std::cout << "known casts: all checks passed\n";
	return 0;
}
