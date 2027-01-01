// Expressions as steps, included by CommandList.cpp after the operators.
//
// A parsed expression is a tree of nodes that ask each other through virtual functions,
// each with the strings it was parsed from, which is the form the optimiser works on.
// What it leaves is mostly variables, constants and arithmetic, evaluated every frame or on every draw.
// CommandListExpression::compile() writes that down as one block of steps, and the tree is let go.
//
// The results are the same to the last bit:
// every step applies the operator's own function,
// and operands that look something up are asked in the order the tree asks them, the right hand side first.

// Operators given steps of their own. The others are called through a pointer.
#define STEP_OPERATORS(X) \
	X(ADD,           addition_operatorT) \
	X(SUBTRACT,      subtraction_operatorT) \
	X(MULTIPLY,      multiplication_operatorT) \
	X(DIVIDE,        division_operatorT) \
	X(LESS,          less_operatorT) \
	X(LESS_EQUAL,    less_equal_operatorT) \
	X(GREATER,       greater_operatorT) \
	X(GREATER_EQUAL, greater_equal_operatorT) \
	X(EQUAL,         equality_operatorT) \
	X(NOT_EQUAL,     inequality_operatorT) \
	X(IDENTICAL,     identical_operatorT) \
	X(NOT_IDENTICAL, not_identical_operatorT) \
	X(AND,           and_operatorT) \
	X(OR,            or_operatorT)

// Every step works on one value, the accumulator, and an operator takes its other operand from
// a constant or a variable on its right, the same on its left, or the stack, on its right.
enum class ExpressionStepCode : uint8_t {
	RETURN,
	SET_CONSTANT,
	SET_VARIABLE,
	SET_INI_PARAM,
	SET_NODE,
	PUSH,
	NOT,
	NEGATE,
	APPLY_UNARY,
	APPLY_STACK,
#define X(name, op) name##_RIGHT_CONSTANT, name##_RIGHT_VARIABLE, name##_LEFT_CONSTANT, name##_LEFT_VARIABLE, name##_RIGHT_STACK,
	STEP_OPERATORS(X)
#undef X
};

struct ExpressionStep {
	ExpressionStepCode code = ExpressionStepCode::RETURN;
	union {
		float constant = 0;
		unsigned ini_param; // Counted in floats
	};
	union {
		const float *variable = nullptr;
		CommandListEvaluatable *node;
		CommandListOperator::Function apply;
	};
};

class ExpressionSteps : public CommandListEvaluatable {
	// Deeper expressions than anyone writes stay a tree:
	static constexpr unsigned STACK_SIZE = 16;

	std::unique_ptr<ExpressionStep[]> steps;
	// Only when some step still asks a node of it:
	std::shared_ptr<CommandListEvaluatable> tree;

	struct Writer {
		std::vector<ExpressionStep> steps;
		unsigned depth = 0;
		unsigned deepest = 0;
		bool asks_nodes = false;

		void Begin()
		{
			steps.clear();
			depth = deepest = 0;
			asks_nodes = false;
		}

		ExpressionStep& Add(ExpressionStepCode code)
		{
			steps.emplace_back();
			steps.back().code = code;
			return steps.back();
		}

		static ExpressionStepCode Offset(ExpressionStepCode code, unsigned by)
		{
			return (ExpressionStepCode)((uint8_t)code + by);
		}

		// The first of the five steps of an operator, or RETURN when it has none.
		static ExpressionStepCode FirstStep(CommandListOperator::Function function)
		{
#define X(name, op) if (function == &op::apply) return ExpressionStepCode::name##_RIGHT_CONSTANT;
			STEP_OPERATORS(X)
#undef X
			return ExpressionStepCode::RETURN;
		}

		static CommandListOperand* ConstantOrVariable(CommandListEvaluatable *node)
		{
			auto operand = known_cast<CommandListOperand*>(node);

			if (operand && (operand->type == ParamOverrideType::VALUE || operand->type == ParamOverrideType::VARIABLE))
				return operand;
			return nullptr;
		}

		// first is the constant form of a pair whose other half is the variable form.
		void AddWithOperand(ExpressionStepCode first, const CommandListOperand *operand)
		{
			if (operand->type == ParamOverrideType::VALUE)
				Add(first).constant = operand->val;
			else
				Add(Offset(first, 1)).variable = operand->var_ftarget;
		}

		void WriteOperand(CommandListOperand *operand)
		{
			switch (operand->type) {
				case ParamOverrideType::VALUE:
				case ParamOverrideType::VARIABLE:
					AddWithOperand(ExpressionStepCode::SET_CONSTANT, operand);
					break;
				case ParamOverrideType::INI_PARAM:
				{
					DirectX::XMFLOAT4 vector;
					Add(ExpressionStepCode::SET_INI_PARAM).ini_param = operand->param_idx * 4
						+ (unsigned)(&(vector.*operand->param_component) - &vector.x);
					break;
				}
				default:
					WriteNode(operand);
					break;
			}
		}

		void WriteNode(CommandListEvaluatable *node)
		{
			Add(ExpressionStepCode::SET_NODE).node = node;
			asks_nodes = true;
		}

		void WriteUnary(CommandListOperator *op)
		{
			CommandListOperator::Function function = op->function();

			Write(op->rhs.get());
			if (function == &unary_not_operatorT::apply)
				Add(ExpressionStepCode::NOT);
			else if (function == &unary_negate_operatorT::apply)
				Add(ExpressionStepCode::NEGATE);
			else
				Add(ExpressionStepCode::APPLY_UNARY).apply = function;
		}

		void WriteBinary(CommandListOperator *op)
		{
			CommandListOperator::Function function = op->function();
			ExpressionStepCode first = FirstStep(function);

			if (first != ExpressionStepCode::RETURN) {
				if (CommandListOperand *right = ConstantOrVariable(op->rhs.get())) {
					Write(op->lhs.get());
					AddWithOperand(first, right);
					return;
				}
				if (CommandListOperand *left = ConstantOrVariable(op->lhs.get())) {
					Write(op->rhs.get());
					AddWithOperand(Offset(first, 2), left);
					return;
				}
			}

			Write(op->rhs.get());
			Add(ExpressionStepCode::PUSH);
			deepest = std::max(deepest, ++depth);
			Write(op->lhs.get());
			depth--;
			if (first != ExpressionStepCode::RETURN)
				Add(Offset(first, 4));
			else
				Add(ExpressionStepCode::APPLY_STACK).apply = function;
		}

		void Write(CommandListEvaluatable *node)
		{
			if (auto operand = known_cast<CommandListOperand*>(node))
				WriteOperand(operand);
			else if (auto op = known_cast<CommandListOperator*>(node))
				op->lhs ? WriteBinary(op) : WriteUnary(op);
			else
				WriteNode(node);
		}
	};

public:
	// Null when the expression has to stay the tree it is.
	static std::shared_ptr<ExpressionSteps> FromTree(const std::shared_ptr<CommandListEvaluatable> &tree)
	{
		// The space for the steps is used again for the next one, under the engine lock:
		static Writer writer;

		writer.Begin();
		writer.Write(tree.get());
		writer.Add(ExpressionStepCode::RETURN);
		if (writer.deepest > STACK_SIZE)
			return nullptr;

		auto result = std::make_shared<ExpressionSteps>();
		result->steps = std::make_unique<ExpressionStep[]>(writer.steps.size());
		std::copy(writer.steps.begin(), writer.steps.end(), result->steps.get());
		if (writer.asks_nodes)
			result->tree = tree;
		return result;
	}

	float evaluate(CommandListState *state, HackerDevice *device) override
	{
		float stack[STACK_SIZE];
		float *top = stack;
		float value = 0;

		for (const ExpressionStep *step = steps.get(); ; step++) {
			switch (step->code) {
				case ExpressionStepCode::RETURN:
					return value;
				case ExpressionStepCode::SET_CONSTANT:
					value = step->constant;
					break;
				case ExpressionStepCode::SET_VARIABLE:
					value = *step->variable;
					break;
				case ExpressionStepCode::SET_INI_PARAM:
					value = (&G->iniParams[0].x)[step->ini_param];
					break;
				case ExpressionStepCode::SET_NODE:
					value = step->node->evaluate(state, device);
					break;
				case ExpressionStepCode::PUSH:
					*top++ = value;
					break;
				case ExpressionStepCode::NOT:
					value = unary_not_operatorT::apply(0, value);
					break;
				case ExpressionStepCode::NEGATE:
					value = unary_negate_operatorT::apply(0, value);
					break;
				case ExpressionStepCode::APPLY_UNARY:
					value = step->apply(std::numeric_limits<float>::quiet_NaN(), value);
					break;
				case ExpressionStepCode::APPLY_STACK:
					value = step->apply(value, *--top);
					break;
#define X(name, op) \
				case ExpressionStepCode::name##_RIGHT_CONSTANT: value = op::apply(value, step->constant); break; \
				case ExpressionStepCode::name##_RIGHT_VARIABLE: value = op::apply(value, *step->variable); break; \
				case ExpressionStepCode::name##_LEFT_CONSTANT:  value = op::apply(step->constant, value); break; \
				case ExpressionStepCode::name##_LEFT_VARIABLE:  value = op::apply(*step->variable, value); break; \
				case ExpressionStepCode::name##_RIGHT_STACK:    value = op::apply(value, *--top); break;
				STEP_OPERATORS(X)
#undef X
			}
		}
	}

	// The optimiser is done by the time there are steps:
	bool static_evaluate(float *ret, HackerDevice *device, bool evaluate_variables) override { return false; }
	bool optimise(HackerDevice *device, std::shared_ptr<CommandListEvaluatable> *replacement) override { return false; }
};

#undef STEP_OPERATORS

void CommandListExpression::compile()
{
	if (!evaluatable || variable || known_cast<ExpressionSteps*>(evaluatable.get()))
		return;

	auto operand = known_cast<CommandListOperand*>(evaluatable.get());
	if (operand && operand->type == ParamOverrideType::VARIABLE) {
		variable = operand->var_ftarget;
		evaluatable = nullptr;
		return;
	}

	if (auto steps = ExpressionSteps::FromTree(evaluatable))
		evaluatable = steps;
}
