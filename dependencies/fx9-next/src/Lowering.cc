/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is licensed under MIT license. for more details, see LICENSE.txt.
 */

#include "fx9next/Lowering.h"

#include <sstream>
#include <cctype>
#include <unordered_map>
#include <unordered_set>

namespace fx9next {
namespace {

std::string
trim(const std::string &value)
{
    const size_t first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return std::string();
    }
    const size_t last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

const Function *
findFunction(const TranslationUnit &unit, const std::string &name)
{
    for (std::vector<Function>::const_iterator it = unit.functions.begin(); it != unit.functions.end(); ++it) {
        if (it->name == name) {
            return &*it;
        }
    }
    return nullptr;
}

const Annotation *
findAnnotation(const std::vector<Annotation> &annotations, const char *name)
{
    for (std::vector<Annotation>::const_iterator it = annotations.begin(); it != annotations.end(); ++it) {
        if (it->name == name) {
            return &*it;
        }
    }
    return nullptr;
}

ShaderExpressionKind
lowerExpressionKind(ExprKind kind)
{
    return static_cast<ShaderExpressionKind>(kind);
}

ShaderStatementKind
lowerStatementKind(StmtKind kind)
{
    return static_cast<ShaderStatementKind>(kind);
}

typedef std::unordered_map<std::string, Type> TypeMap;

void
collectSampleRelationships(const Expr *expression, std::unordered_map<std::string, std::string> &relationships,
    std::unordered_set<std::string> &ambiguous)
{
    if (!expression) {
        return;
    }
    if (expression->kind == kExprCall &&
        (expression->name == "Sample" || expression->name == "SampleLevel" || expression->name == "SampleBias" ||
            expression->name == "SampleGrad") && expression->kids.size() >= 3) {
        const Expr *method = expression->kids[0].get();
        const Expr *receiver = method && method->kind == kExprMember && method->kids.size() == 1 ? method->kids[0].get() : nullptr;
        const Expr *sampler = expression->kids[1].get();
        if (receiver && receiver->kind == kExprIdent && sampler && sampler->kind == kExprIdent) {
            std::unordered_map<std::string, std::string>::const_iterator it = relationships.find(sampler->name);
            if (it != relationships.end() && it->second != receiver->name) {
                ambiguous.insert(sampler->name);
            }
            else {
                relationships[sampler->name] = receiver->name;
            }
        }
    }
    for (std::vector<std::unique_ptr<Expr> >::const_iterator it = expression->kids.begin(); it != expression->kids.end(); ++it) {
        collectSampleRelationships(it->get(), relationships, ambiguous);
    }
}

void
collectSampleRelationships(const Stmt *statement, std::unordered_map<std::string, std::string> &relationships,
    std::unordered_set<std::string> &ambiguous)
{
    if (!statement) {
        return;
    }
    collectSampleRelationships(statement->expr.get(), relationships, ambiguous);
    collectSampleRelationships(statement->expr2.get(), relationships, ambiguous);
    collectSampleRelationships(statement->expr3.get(), relationships, ambiguous);
    collectSampleRelationships(statement->thenStmt.get(), relationships, ambiguous);
    collectSampleRelationships(statement->elseStmt.get(), relationships, ambiguous);
    for (std::vector<std::unique_ptr<Stmt> >::const_iterator it = statement->kids.begin(); it != statement->kids.end(); ++it) {
        collectSampleRelationships(it->get(), relationships, ambiguous);
    }
}

void
collectCalledFunctions(const Expr *expression, std::unordered_set<std::string> &names)
{
    if (!expression) {
        return;
    }
    if (expression->kind == kExprCall && !expression->name.empty() && expression->name != "Sample" &&
        expression->name != "SampleLevel") {
        names.insert(expression->name);
    }
    for (std::vector<std::unique_ptr<Expr> >::const_iterator it = expression->kids.begin(); it != expression->kids.end(); ++it) {
        collectCalledFunctions(it->get(), names);
    }
}

void
collectCalledFunctions(const Stmt *statement, std::unordered_set<std::string> &names)
{
    if (!statement) {
        return;
    }
    collectCalledFunctions(statement->expr.get(), names);
    collectCalledFunctions(statement->expr2.get(), names);
    collectCalledFunctions(statement->expr3.get(), names);
    collectCalledFunctions(statement->thenStmt.get(), names);
    collectCalledFunctions(statement->elseStmt.get(), names);
    for (std::vector<std::unique_ptr<Stmt> >::const_iterator it = statement->kids.begin(); it != statement->kids.end(); ++it) {
        collectCalledFunctions(it->get(), names);
    }
}

Type
arrayElementType(const Type &type)
{
    Type result = type;
    if (type.kind == kTypeArray) {
        result.kind = type.rows > 1 && type.columns > 1 ? kTypeMatrix : type.rows > 1 ? kTypeVector : type.scalar;
        result.arraySize = 0;
    }
    else if (type.isMatrix()) {
        result = Type::vectorType(type.scalar, type.columns);
    }
    else if (type.isVector()) {
        result.kind = type.scalar;
        result.rows = 1;
    }
    return result;
}

Type
memberType(const Type &base, const std::string &member)
{
    if (base.isVector() && !member.empty()) {
        return member.size() == 1 ? Type::floatType() : Type::vectorType(base.scalar, static_cast<int>(member.size()));
    }
    if (base.isMatrix() && !member.empty() && member[0] == '_') {
        return Type::floatType();
    }
    return Type::voidType();
}

Type
binaryType(const std::string &operation, const Type &left, const Type &right)
{
    if (operation == "<" || operation == ">" || operation == "<=" || operation == ">=" || operation == "==" ||
        operation == "!=" || operation == "&&" || operation == "||") {
        return Type::boolType();
    }
    if (operation == "=" || operation == "+=" || operation == "-=" || operation == "*=" || operation == "/=" ||
        operation == "%=") {
        return left;
    }
    if (!left.isVoid()) {
        return left;
    }
    return right;
}

int
registerIndex(const std::string &value, char prefix)
{
    if (value.size() < 2 || std::tolower(static_cast<unsigned char>(value[0])) != prefix) {
        return -1;
    }
    int index = 0;
    for (size_t i = 1; i < value.size(); i++) {
        if (!std::isdigit(static_cast<unsigned char>(value[i]))) {
            return -1;
        }
        index = index * 10 + value[i] - '0';
    }
    return index;
}

int
registerCount(const Type &type)
{
    const int arraySize = type.arraySize > 0 ? type.arraySize : 1;
    return (type.kind == kTypeMatrix ? type.rows : 1) * arraySize;
}

bool
reserveBinding(std::vector<EffectBindingIR> &bindings, const Variable &variable, EffectRegisterSetIR set,
    char registerPrefix, int &next, DiagnosticSink &diagnostics)
{
    const int count = set == kEffectRegisterFloat4 ? registerCount(variable.type) : 1;
    int index = registerIndex(variable.registerName, registerPrefix);
    if (index < 0) {
        index = next;
    }
    for (std::vector<EffectBindingIR>::const_iterator it = bindings.begin(); it != bindings.end(); ++it) {
        if (it->registerSet == set && index < it->registerIndex + it->registerCount && it->registerIndex < index + count) {
            diagnostics.add(kDiagnosticType, kDiagnosticError, "FX9T1004", SourceLocation(), variable.name,
                "register range overlaps " + it->name);
            return false;
        }
    }
    EffectBindingIR binding;
    binding.name = variable.name;
    binding.textureName = variable.textureName;
    binding.type = variable.type;
    binding.registerSet = set;
    binding.registerIndex = index;
    binding.registerCount = count;
    bindings.push_back(binding);
    next = std::max(next, index + count);
    return true;
}

std::unique_ptr<ShaderExpressionIR>
lowerExpression(const Expr *expression, const TypeMap &symbols, const TypeMap &functions)
{
    if (!expression) {
        return std::unique_ptr<ShaderExpressionIR>();
    }
    std::unique_ptr<ShaderExpressionIR> result(new ShaderExpressionIR());
    result->kind = lowerExpressionKind(expression->kind);
    result->type = expression->type;
    result->name = expression->name;
    result->operation = expression->op;
    result->floatValue = expression->floatValue;
    result->intValue = expression->intValue;
    result->boolValue = expression->boolValue;
    for (std::vector<std::unique_ptr<Expr> >::const_iterator it = expression->kids.begin(); it != expression->kids.end(); ++it) {
        result->children.push_back(lowerExpression(it->get(), symbols, functions));
    }
    if (result->type.isVoid()) {
        switch (expression->kind) {
        case kExprIdent: {
            TypeMap::const_iterator it = symbols.find(expression->name);
            if (it != symbols.end()) {
                result->type = it->second;
            }
            break;
        }
        case kExprUnary:
            if (!result->children.empty()) {
                result->type = expression->op == "!" ? Type::boolType() : result->children[0]->type;
            }
            break;
        case kExprBinary:
            if (result->children.size() == 2) {
                result->type = binaryType(expression->op, result->children[0]->type, result->children[1]->type);
            }
            break;
        case kExprTernary:
            if (result->children.size() == 3) {
                result->type = result->children[1]->type;
            }
            break;
        case kExprCall: {
            TypeMap::const_iterator it = functions.find(expression->name);
            if (it != functions.end()) {
                result->type = it->second;
            }
            break;
        }
        case kExprMember:
            if (!result->children.empty()) {
                result->type = memberType(result->children[0]->type, expression->name);
            }
            break;
        case kExprIndex:
            if (!result->children.empty()) {
                result->type = arrayElementType(result->children[0]->type);
            }
            break;
        default:
            break;
        }
    }
    return result;
}

std::unique_ptr<ShaderStatementIR>
lowerStatement(const Stmt *statement, TypeMap &symbols, const TypeMap &functions)
{
    if (!statement) {
        return std::unique_ptr<ShaderStatementIR>();
    }
    std::unique_ptr<ShaderStatementIR> result(new ShaderStatementIR());
    result->kind = lowerStatementKind(statement->kind);
    result->variableType = statement->varType;
    result->name = statement->name;
    result->semantic = statement->semantic;
    result->expression = lowerExpression(statement->expr.get(), symbols, functions);
    result->condition = lowerExpression(statement->expr2.get(), symbols, functions);
    result->iteration = lowerExpression(statement->expr3.get(), symbols, functions);
    if (statement->kind == kStmtVar && !statement->name.empty()) {
        symbols[statement->name] = statement->varType;
    }
    result->thenStatement = lowerStatement(statement->thenStmt.get(), symbols, functions);
    result->elseStatement = lowerStatement(statement->elseStmt.get(), symbols, functions);
    for (std::vector<std::unique_ptr<Stmt> >::const_iterator it = statement->kids.begin(); it != statement->kids.end(); ++it) {
        result->children.push_back(lowerStatement(it->get(), symbols, functions));
    }
    return result;
}

const Type *
resolveStruct(const TranslationUnit &unit, const Type &type)
{
    if (type.kind != kTypeStruct) {
        return nullptr;
    }
    if (!type.members.empty()) {
        return &type;
    }
    for (std::vector<Variable>::const_iterator it = unit.variables.begin(); it != unit.variables.end(); ++it) {
        if (it->type.kind == kTypeStruct && it->type.name == type.name && !it->type.members.empty()) {
            return &it->type;
        }
    }
    return nullptr;
}

void
collectStructs(const TranslationUnit &unit, const Type &type, std::vector<ShaderStructIR> &structs)
{
    const Type *structure = resolveStruct(unit, type);
    if (!structure) {
        return;
    }
    for (std::vector<ShaderStructIR>::const_iterator it = structs.begin(); it != structs.end(); ++it) {
        if (it->name == structure->name) {
            return;
        }
    }
    ShaderStructIR lowered;
    lowered.name = structure->name;
    lowered.members = structure->members;
    structs.push_back(lowered);
    for (std::vector<std::pair<std::string, Type> >::const_iterator member = structure->members.begin();
         member != structure->members.end(); ++member) {
        collectStructs(unit, member->second, structs);
    }
}

ShaderModuleIR
makeShader(const TranslationUnit &unit, const Function &function, ShaderStage stage)
{
    ShaderModuleIR shader;
    shader.stage = stage;
    shader.entryPoint = function.name;
    if (!unit.shaderSource.empty()) {
        // A bytecode stage only needs an entry key here. Its live interface
        // is obtained from CTAB and the shader signature, after optimization.
        return shader;
    }
    for (std::vector<Variable>::const_iterator it = unit.variables.begin(); it != unit.variables.end(); ++it) {
        ShaderGlobalIR global;
        global.name = it->name;
        global.type = it->type;
        global.semantic = it->semantic;
        global.registerName = it->registerName;
        global.textureName = it->textureName;
        shader.globals.push_back(global);
    }
    std::vector<Type> types;
    for (std::vector<Parameter>::const_iterator it = function.params.begin(); it != function.params.end(); ++it) {
        types.push_back(it->type);
    }
    types.push_back(function.returnType);
    for (std::vector<Type>::const_iterator type = types.begin(); type != types.end(); ++type) {
        collectStructs(unit, *type, shader.structs);
    }
    for (std::vector<Parameter>::const_iterator it = function.params.begin(); it != function.params.end(); ++it) {
        ShaderParameterIR parameter;
        parameter.name = it->name;
        parameter.type = it->type;
        parameter.semantic = it->semantic;
        parameter.input = !it->isOut;
        parameter.output = it->isOut;
        if (parameter.input) {
            shader.inputs.push_back(parameter);
        }
        else {
            shader.outputs.push_back(parameter);
        }
    }
    if (!function.returnType.isVoid()) {
        ShaderParameterIR output;
        output.name = "$return";
        output.type = function.returnType;
        output.semantic = function.returnSemantic;
        output.input = false;
        output.output = true;
        shader.outputs.push_back(output);
    }
    TypeMap symbols, functions;
    for (std::vector<Variable>::const_iterator it = unit.variables.begin(); it != unit.variables.end(); ++it) {
        symbols[it->name] = it->type;
    }
    for (std::vector<Function>::const_iterator it = unit.functions.begin(); it != unit.functions.end(); ++it) {
        functions[it->name] = it->returnType;
    }
    const Function *entry = &function;
    for (size_t i = 0; i < unit.functions.size(); i++) {
        const Function &source = unit.functions[i];
        ShaderFunctionIR declaration;
        declaration.name = source.name;
        declaration.returnType = source.returnType;
        declaration.returnSemantic = source.returnSemantic;
        TypeMap functionSymbols = symbols;
        for (std::vector<Parameter>::const_iterator it = source.params.begin(); it != source.params.end(); ++it) {
            ShaderParameterIR parameter;
            parameter.name = it->name;
            parameter.type = it->type;
            parameter.semantic = it->semantic;
            parameter.input = !it->isOut;
            parameter.output = it->isOut;
            declaration.parameters.push_back(parameter);
            functionSymbols[it->name] = it->type;
        }
        declaration.body = lowerStatement(source.body.get(), functionSymbols, functions);
        if (source.name == entry->name) {
            shader.functions.insert(shader.functions.begin(), declaration);
        }
        else {
            shader.functions.push_back(declaration);
        }
    }
    return shader;
}

} /* namespace anonymous */

bool
Lowering::lowerScript(const std::string &text, std::vector<EffectScriptCommandIR> &commands,
    const std::string &entity, DiagnosticSink &diagnostics) const
{
    size_t offset = 0;
    while (offset < text.size()) {
        const size_t end = text.find(';', offset);
        if (end == std::string::npos) {
            if (text.find_first_not_of(" \t\r\n", offset) != std::string::npos) {
                diagnostics.add(kDiagnosticEffect, kDiagnosticError, "FX9E1001", SourceLocation(), entity,
                    "script command is missing a terminating semicolon");
                return false;
            }
            break;
        }
        const std::string command = text.substr(offset, end - offset);
        offset = end + 1;
        const size_t equals = command.find('=');
        if (equals == std::string::npos) {
            continue;
        }
        const std::string key = trim(command.substr(0, equals));
        const std::string value = trim(command.substr(equals + 1));
        EffectScriptCommandIR lowered;
        lowered.name = key;
        lowered.value = value;
        lowered.index = 0;
        if (key == "RenderColorTarget" || key == "RenderColorTarget0") {
            lowered.type = kEffectScriptRenderColorTarget;
        }
        else if (key.size() == 18 && key.compare(0, 17, "RenderColorTarget") == 0 && key[17] >= '1' &&
            key[17] <= '3') {
            lowered.type = kEffectScriptRenderColorTarget;
            lowered.index = key[17] - '0';
        }
        else if (key == "RenderDepthStencilTarget") {
            lowered.type = kEffectScriptRenderDepthStencilTarget;
        }
        else if (key == "Clear" || key == "ClearSetColor" || key == "ClearSetDepth" || key == "ClearSetStencil") {
            lowered.type = kEffectScriptClear;
        }
        else if (key == "Pass") {
            lowered.type = kEffectScriptPass;
        }
        else if (key == "Draw") {
            lowered.type = kEffectScriptDraw;
        }
        else if (key == "ScriptExternal") {
            lowered.type = kEffectScriptExternal;
        }
        else if (key == "LoopByCount" || key == "LoopGetIndex" || key == "LoopEnd") {
            lowered.type = kEffectScriptLoop;
        }
        else {
            diagnostics.add(kDiagnosticEffect, kDiagnosticError, "FX9E1002", SourceLocation(), entity,
                "unknown script command: " + key);
            return false;
        }
        commands.push_back(lowered);
    }
    return true;
}

bool
Lowering::lower(const TranslationUnit &unit, std::vector<ShaderModuleIR> &shaders, EffectModuleIR &effect,
    DiagnosticSink &diagnostics) const
{
    shaders.clear();
    effect.resources.clear();
    effect.bindings.clear();
    effect.techniques.clear();
    diagnostics.clear();
    int nextFloat4 = 0, nextSampler = 0, nextTexture = 0;
    for (std::vector<Variable>::const_iterator variable = unit.variables.begin(); variable != unit.variables.end();
         ++variable) {
        EffectRegisterSetIR set = kEffectRegisterFloat4;
        char prefix = 'c';
        int *next = &nextFloat4;
        if (variable->type.isSampler()) {
            set = kEffectRegisterSampler;
            prefix = 's';
            next = &nextSampler;
        }
        else if (variable->type.kind == kTypeTexture) {
            set = kEffectRegisterTexture;
            prefix = 't';
            next = &nextTexture;
        }
        if (variable->type.kind != kTypeString && variable->type.kind != kTypeStruct) {
            if (!unit.shaderSource.empty()) {
                // FXC/vkd3d allocates only live registers, separately per stage.
                // Reserving synthetic ranges here can conflict with a later
                // explicit register even when the two variables never coexist.
                EffectBindingIR binding;
                binding.name = variable->name;
                binding.textureName = variable->textureName;
                binding.type = variable->type;
                binding.registerSet = set;
                binding.registerIndex = -1;
                binding.registerCount = 0;
                effect.bindings.push_back(binding);
            }
            else if (!reserveBinding(effect.bindings, *variable, set, prefix, *next, diagnostics)) {
                return false;
            }
        }
        if (variable->type.kind == kTypeTexture) {
            EffectResourceIR resource;
            resource.name = variable->name;
            resource.type = variable->semantic.empty() ? "TEXTURE" : variable->semantic;
            resource.format = "";
            resource.mipLevels = 1;
            resource.shared = false;
            const Annotation *format = findAnnotation(variable->annotations, "Format");
            const Annotation *mipLevels = findAnnotation(variable->annotations, "Miplevels");
            if (format && format->kind == Annotation::kAnnString) {
                resource.format = format->sval;
            }
            if (mipLevels && mipLevels->kind == Annotation::kAnnInt) {
                resource.mipLevels = mipLevels->ival;
            }
            effect.resources.push_back(resource);
        }
    }
    std::unordered_map<std::string, std::string> sampleRelationships;
    std::unordered_set<std::string> ambiguousSamplers;
    std::vector<std::string> pendingFunctions;
    for (std::vector<Technique>::const_iterator technique = unit.techniques.begin(); technique != unit.techniques.end(); ++technique) {
        for (std::vector<Pass>::const_iterator pass = technique->passes.begin(); pass != technique->passes.end(); ++pass) {
            if (!pass->vsEntry.empty()) {
                pendingFunctions.push_back(pass->vsEntry);
            }
            if (!pass->psEntry.empty()) {
                pendingFunctions.push_back(pass->psEntry);
            }
        }
    }
    std::unordered_set<std::string> visitedFunctions;
    while (!pendingFunctions.empty()) {
        const std::string name = pendingFunctions.back();
        pendingFunctions.pop_back();
        if (!visitedFunctions.insert(name).second) {
            continue;
        }
        const Function *function = findFunction(unit, name);
        if (!function) {
            continue;
        }
        collectSampleRelationships(function->body.get(), sampleRelationships, ambiguousSamplers);
        std::unordered_set<std::string> calledFunctions;
        collectCalledFunctions(function->body.get(), calledFunctions);
        pendingFunctions.insert(pendingFunctions.end(), calledFunctions.begin(), calledFunctions.end());
    }
    if (!ambiguousSamplers.empty()) {
        const std::string &name = *ambiguousSamplers.begin();
        diagnostics.add(kDiagnosticEffect, kDiagnosticError, "FX9T1006", SourceLocation(), name,
            "sampler is used with multiple textures: " + name);
        return false;
    }
    for (std::vector<EffectBindingIR>::iterator binding = effect.bindings.begin(); binding != effect.bindings.end(); ++binding) {
        if (binding->registerSet == kEffectRegisterSampler && binding->textureName.empty()) {
            std::unordered_map<std::string, std::string>::const_iterator it = sampleRelationships.find(binding->name);
            if (it != sampleRelationships.end()) {
                binding->textureName = it->second;
            }
        }
    }
    for (std::vector<Variable>::const_iterator variable = unit.variables.begin(); variable != unit.variables.end();
         ++variable) {
        if (!variable->type.isSampler()) {
            continue;
        }
        std::string textureName = variable->textureName;
        if (textureName.empty()) {
            const EffectBindingIR *binding = nullptr;
            for (std::vector<EffectBindingIR>::const_iterator it = effect.bindings.begin(); it != effect.bindings.end(); ++it) {
                if (it->name == variable->name && it->registerSet == kEffectRegisterSampler) {
                    binding = &*it;
                    break;
                }
            }
            if (binding) {
                textureName = binding->textureName;
            }
        }
        if (textureName.empty()) {
            continue;
        }
        bool found = false;
        for (std::vector<EffectResourceIR>::const_iterator resource = effect.resources.begin();
             resource != effect.resources.end(); ++resource) {
            if (resource->name == textureName) {
                found = true;
                break;
            }
        }
        if (!found) {
            diagnostics.add(kDiagnosticEffect, kDiagnosticError, "FX9T1005", SourceLocation(), variable->name,
                "sampler texture does not resolve: " + textureName);
            return false;
        }
    }
    for (std::vector<Technique>::const_iterator technique = unit.techniques.begin(); technique != unit.techniques.end();
         ++technique) {
        EffectTechniqueIR loweredTechnique;
        loweredTechnique.name = technique->name;
        const Annotation *techniqueScript = findAnnotation(technique->annotations, "Script");
        if (techniqueScript && techniqueScript->kind == Annotation::kAnnString &&
            !lowerScript(techniqueScript->sval, loweredTechnique.script, technique->name, diagnostics)) {
            return false;
        }
        for (std::vector<Pass>::const_iterator pass = technique->passes.begin(); pass != technique->passes.end(); ++pass) {
            EffectPassIR loweredPass;
            loweredPass.name = pass->name;
            const Annotation *passScript = findAnnotation(pass->annotations, "Script");
            if (passScript && passScript->kind == Annotation::kAnnString &&
                !lowerScript(passScript->sval, loweredPass.script, technique->name + "/" + pass->name, diagnostics)) {
                return false;
            }
            for (std::vector<PassState>::const_iterator state = pass->states.begin(); state != pass->states.end(); ++state) {
                if (state->compileProfile.empty()) {
                    loweredPass.renderStates.push_back(std::make_pair(state->name, state->value));
                }
            }
            if (!pass->vsEntry.empty()) {
                const Function *function = findFunction(unit, pass->vsEntry);
                if (!function) {
                    diagnostics.add(kDiagnosticType, kDiagnosticError, "FX9T1002", SourceLocation(), pass->name,
                        "vertex shader entry does not resolve: " + pass->vsEntry);
                    return false;
                }
                ShaderModuleIR shader = makeShader(unit, *function, kShaderStageVertex);
                loweredPass.shaders.push_back(shader);
                shaders.push_back(shader);
            }
            if (!pass->psEntry.empty()) {
                const Function *function = findFunction(unit, pass->psEntry);
                if (!function) {
                    diagnostics.add(kDiagnosticType, kDiagnosticError, "FX9T1003", SourceLocation(), pass->name,
                        "pixel shader entry does not resolve: " + pass->psEntry);
                    return false;
                }
                ShaderModuleIR shader = makeShader(unit, *function, kShaderStagePixel);
                loweredPass.shaders.push_back(shader);
                shaders.push_back(shader);
            }
            loweredTechnique.passes.push_back(loweredPass);
        }
        effect.techniques.push_back(loweredTechnique);
    }
    return !diagnostics.hasErrors();
}

} /* namespace fx9next */
