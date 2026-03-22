#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class SUnrealAssistantConsole : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SUnrealAssistantConsole) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

private:
	FReply HandleStartHttpServer() const;
	bool CanStartHttpServer() const;
	FText GetStartButtonLabel() const;
	FText GetStatusText() const;
	FText GetRecentRequestsText() const;
};
