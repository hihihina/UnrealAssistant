#include "UI/SUnrealAssistantConsole.h"

#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSeparator.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#include "UnrealAssistantModule.h"

void SUnrealAssistantConsole::Construct(const FArguments& InArgs)
{
	ChildSlot
	[
		SNew(SBorder)
		.Padding(12.0f)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("UnrealAssistant Console")))
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 8.0f, 0.0f, 0.0f)
			[
				SNew(SButton)
				.IsEnabled(this, &SUnrealAssistantConsole::CanStartHttpServer)
				.OnClicked(this, &SUnrealAssistantConsole::HandleStartHttpServer)
				[
					SNew(STextBlock)
					.Text(this, &SUnrealAssistantConsole::GetStartButtonLabel)
				]
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 12.0f, 0.0f, 0.0f)
			[
				SNew(STextBlock)
				.Text(this, &SUnrealAssistantConsole::GetStatusText)
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 12.0f, 0.0f, 6.0f)
			[
				SNew(SSeparator)
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("Recent Requests")))
			]
			+ SVerticalBox::Slot()
			.FillHeight(1.0f)
			.Padding(0.0f, 8.0f, 0.0f, 0.0f)
			[
				SNew(SScrollBox)
				+ SScrollBox::Slot()
				[
					SNew(STextBlock)
					.Text(this, &SUnrealAssistantConsole::GetRecentRequestsText)
				]
			]
		]
	];
}

FReply SUnrealAssistantConsole::HandleStartHttpServer() const
{
	FUnrealAssistantModule::Get().StartHttpServer();
	return FReply::Handled();
}

bool SUnrealAssistantConsole::CanStartHttpServer() const
{
	return !FUnrealAssistantModule::Get().IsHttpServerRunning();
}

FText SUnrealAssistantConsole::GetStartButtonLabel() const
{
	return FText::FromString(FUnrealAssistantModule::Get().IsHttpServerRunning() ? TEXT("HTTP Server Running") : TEXT("Start HTTP Server"));
}

FText SUnrealAssistantConsole::GetStatusText() const
{
	return FText::FromString(FUnrealAssistantModule::Get().BuildStatusSummaryText());
}

FText SUnrealAssistantConsole::GetRecentRequestsText() const
{
	return FText::FromString(FUnrealAssistantModule::Get().BuildRecentRequestsText());
}
