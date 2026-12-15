#pragma once

class BaseEditor
{
public:
	BaseEditor() = default;
	virtual ~BaseEditor() = default;

	virtual void Init() { void(); }
	virtual void Update() { void(); }
	virtual void DrawUI() { void(); }
	virtual void PreDraw() { void(); }

};
